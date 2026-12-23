/*
 * light weight WS2812 lib V2.0b
 *
 * Controls WS2811/WS2812/WS2812B RGB-LEDs
 * Author: Tim (cpldcpu@gmail.com)
 *
 * Jan 18th, 2014  v2.0b Initial Version
 * Nov 29th, 2015  v2.3  Added SK6812RGBW support
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
#include <avr/interrupt.h>
#include <avr/io.h>
#include <util/delay.h>
#include "ws2812.h"
#include "pin_defs.h"
#ifdef WS2812_DEFER_LATCH_WAIT
#    include "timer.h"
#endif

#define pinmask(pin) (_BV((pin) & 0xF))

/*
  This routine writes an array of bytes with RGB values to the Dataout pin
  using the fast 800kHz clockless WS2811/2812 protocol.
*/

// Fixed cycles used by the inner loop
#define w_fixedlow 2
#define w_fixedhigh 4
#define w_fixedtotal 8

// Insert NOPs to match the timing, if possible
#define w_zerocycles (((F_CPU / 1000) * WS2812_T0H) / 1000000)
#define w_onecycles (((F_CPU / 1000) * WS2812_T1H + 500000) / 1000000)
#define w_totalcycles (((F_CPU / 1000) * WS2812_TIMING + 500000) / 1000000)

// w1_nops - nops between rising edge and falling edge - low
#if w_zerocycles >= w_fixedlow
#    define w1_nops (w_zerocycles - w_fixedlow)
#else
#    define w1_nops 0
#endif

// w2_nops - nops between fe low and fe high
#if w_onecycles >= (w_fixedhigh + w1_nops)
#    define w2_nops (w_onecycles - w_fixedhigh - w1_nops)
#else
#    define w2_nops 0
#endif

// w3_nops - nops to complete loop
#if w_totalcycles >= (w_fixedtotal + w1_nops + w2_nops)
#    define w3_nops (w_totalcycles - w_fixedtotal - w1_nops - w2_nops)
#else
#    define w3_nops 0
#endif

// The only critical timing parameter is the minimum pulse length of the "0"
// Warn or throw error if this timing can not be met with current F_CPU settings.
#define w_lowtime ((w1_nops + w_fixedlow) * 1000000) / (F_CPU / 1000)
#if w_lowtime > 550
#    error "Light_ws2812: Sorry, the clock speed is too low. Did you set F_CPU correctly?"
#elif w_lowtime > 450
#    warning "Light_ws2812: The timing is critical and may only work on WS2812B, not on WS2812(S)."
#    warning "Please consider a higher clockspeed, if possible"
#endif

#define w_nop1 "nop      \n\t"
#define w_nop2 "rjmp .+0 \n\t"
#define w_nop4 w_nop2 w_nop2
#define w_nop8 w_nop4 w_nop4
#define w_nop16 w_nop8 w_nop8

#ifdef WS2812_FRAME_DELTA
#    if !defined(WS2812_DEFER_LATCH_WAIT) || defined(WS2812_RGBW)
#        error "WS2812_FRAME_DELTA requires deferred latch wait and RGB LEDs"
#    endif
_Static_assert(WS2812_LED_COUNT * sizeof(ws2812_led_t) <= UINT8_MAX, "WS2812_FRAME_DELTA requires an 8-bit byte count");

static ws2812_led_t ws2812_sent[WS2812_LED_COUNT];
// -1 is clean; INT8_MAX invalidates the entire strip.
static int8_t   dirty_index = INT8_MAX;
static uint16_t last_full;

// Leave room for the next frame and any scheduling jitter.
#define WS2812_FULL_REFRESH_MS 950

void ws2812_force_full(void) {
    dirty_index = INT8_MAX;
}

static inline uint16_t ws2812_full_refresh_remaining_at(uint16_t now) {
    uint16_t elapsed = now - last_full;
    return dirty_index != INT8_MAX && elapsed < WS2812_FULL_REFRESH_MS ? WS2812_FULL_REFRESH_MS - elapsed : 0;
}

uint16_t ws2812_full_refresh_remaining(void) {
    return ws2812_full_refresh_remaining_at(timer_read());
}
#endif

static inline void ws2812_sendarray_mask(uint8_t *data, uint16_t datlen, uint8_t masklo, uint8_t maskhi) {
    uint8_t curbyte, ctr, sreg_prev;

    sreg_prev = SREG;
    cli();

#ifdef WS2812_FRAME_DELTA
    uint8_t  len  = datlen;
    uint8_t *sent = (uint8_t *)ws2812_sent;
    // Snapshot each wire byte in the inter-byte gap.
    asm volatile("byte%=:             \n\t"
                 "       ld    %1,Z+ \n\t"
                 "       st    X+,%1 \n\t"
                 "       ldi   %0,8  \n\t"
#else
    while (datlen--) {
        curbyte = (*data++);

        asm volatile("       ldi   %0,8  \n\t"
#endif
                     "loop%=:            \n\t"
                     "       out   %[port],%[hi] \n\t" //  '1' [01] '0' [01] - re
#if (w1_nops & 1)
                     w_nop1
#endif
#if (w1_nops & 2)
                         w_nop2
#endif
#if (w1_nops & 4)
                             w_nop4
#endif
#if (w1_nops & 8)
                                 w_nop8
#endif
#if (w1_nops & 16)
                     w_nop16
#endif
                     "       sbrs  %1,7  \n\t" //  '1' [03] '0' [02]
                     "       out   %[port],%[lo] \n\t" //  '1' [--] '0' [03] - fe-low
                     "       lsl   %1    \n\t" //  '1' [04] '0' [04]
#if (w2_nops & 1)
                     w_nop1
#endif
#if (w2_nops & 2)
                         w_nop2
#endif
#if (w2_nops & 4)
                             w_nop4
#endif
#if (w2_nops & 8)
                                 w_nop8
#endif
#if (w2_nops & 16)
                     w_nop16
#endif
                     "       out   %[port],%[lo] \n\t" //  '1' [+1] '0' [+1] - fe-high
#if (w3_nops & 1)
                     w_nop1
#endif
#if (w3_nops & 2)
                         w_nop2
#endif
#if (w3_nops & 4)
                             w_nop4
#endif
#if (w3_nops & 8)
                                 w_nop8
#endif
#if (w3_nops & 16)
                     w_nop16
#endif

                     "       dec   %0    \n\t" //  '1' [+2] '0' [+2]
                     "       brne  loop%=\n\t" //  '1' [+3] '0' [+4]
#ifdef WS2812_FRAME_DELTA
                     "       dec   %2    \n\t"
                     "       brne  byte%=\n\t"
                     : "=&d"(ctr), "=&r"(curbyte), "+&r"(len), "+&z"(data), "+&x"(sent)
                     : [port] "I"(_SFR_IO_ADDR(PORTx_ADDRESS(WS2812_DI_PIN))), [hi] "r"(maskhi), [lo] "r"(masklo)
                     : "memory");
#else
                     : "=&d"(ctr)
                     : "r"(curbyte), [port] "I"(_SFR_IO_ADDR(PORTx_ADDRESS(WS2812_DI_PIN))), [hi] "r"(maskhi), [lo] "r"(masklo));
    }
#endif

    SREG = sreg_prev;
}

ws2812_led_t ws2812_leds[WS2812_LED_COUNT];

void ws2812_init(void) {
    DDRx_ADDRESS(WS2812_DI_PIN) |= pinmask(WS2812_DI_PIN);
}

void ws2812_set_color(int index, uint8_t red, uint8_t green, uint8_t blue) {
#ifdef WS2812_FRAME_DELTA
    if ((unsigned int)index >= WS2812_LED_COUNT) return;
    uint8_t       offset = (uint8_t)index * sizeof(ws2812_led_t);
    ws2812_led_t *led    = (ws2812_led_t *)((uint8_t *)ws2812_leds + offset);
    if ((int8_t)index > dirty_index && (led->r != red || led->g != green || led->b != blue)) {
        dirty_index = index;
    }
#else
    ws2812_led_t *led = &ws2812_leds[index];
#endif
    led->r = red;
    led->g = green;
    led->b = blue;
#if defined(WS2812_RGBW)
    ws2812_rgb_to_rgbw(led);
#endif
}

void ws2812_set_color_all(uint8_t red, uint8_t green, uint8_t blue) {
    for (int i = 0; i < WS2812_LED_COUNT; i++) {
        ws2812_set_color(i, red, green, blue);
    }
}

void ws2812_flush(void) {
    const uint16_t full_length = WS2812_LED_COUNT * sizeof(ws2812_led_t);
    uint16_t       length      = full_length;
#ifdef WS2812_DEFER_LATCH_WAIT
    static uint16_t last_end;
    const uint16_t now = timer_read();
#    ifdef WS2812_FRAME_DELTA
    if (ws2812_full_refresh_remaining_at(now)) {
        uint8_t count = dirty_index + 1;
        // Rendering may have overwritten a temporary change.
        while (count) {
            const ws2812_led_t *current = &ws2812_leds[count - 1];
            const ws2812_led_t *sent    = &ws2812_sent[count - 1];
            if (current->r != sent->r || current->g != sent->g || current->b != sent->b) break;
            --count;
        }
        if (!count) {
            dirty_index = -1;
            return;
        }
        length = count * sizeof(ws2812_led_t);
    }
    dirty_index = -1;
#    endif
    // Allow for both partial milliseconds and one pending timer interrupt.
    if ((uint16_t)(now - last_end) < (WS2812_TRST_US + 999UL) / 1000UL + 2) {
        _delay_us(WS2812_TRST_US);
    }
#endif
    uint8_t masklo = ~(pinmask(WS2812_DI_PIN))&PORTx_ADDRESS(WS2812_DI_PIN);
    uint8_t maskhi = pinmask(WS2812_DI_PIN) | PORTx_ADDRESS(WS2812_DI_PIN);

    ws2812_sendarray_mask((uint8_t *)ws2812_leds, length, masklo, maskhi);

#ifdef WS2812_DEFER_LATCH_WAIT
    last_end = timer_read();
#    ifdef WS2812_FRAME_DELTA
    if (length == full_length) last_full = last_end;
#    endif
#else
    _delay_us(WS2812_TRST_US);
#endif
}
