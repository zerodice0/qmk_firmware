/*
Copyright 2011 Jun Wako <wakojun@gmail.com>

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#include <avr/io.h>
#include <avr/interrupt.h>
#include <util/atomic.h>
#include <stdint.h>
#include "timer_avr.h"
#include "timer.h"

// counter resolution 1ms
// NOTE: union { uint32_t timer32; struct { uint16_t dummy; uint16_t timer16; }}
volatile uint32_t timer_count;
static uint32_t   saved_ms;

/** \brief timer initialization
 *
 * FIXME: needs doc
 */
void timer_init(void) {
#if TIMER_PRESCALER == 1
    uint8_t prescaler = _BV(CS00);
#elif TIMER_PRESCALER == 8
    uint8_t prescaler = _BV(CS01);
#elif TIMER_PRESCALER == 64
    uint8_t prescaler = _BV(CS00) | _BV(CS01);
#elif TIMER_PRESCALER == 256
    uint8_t prescaler = _BV(CS02);
#elif TIMER_PRESCALER == 1024
    uint8_t prescaler = _BV(CS00) | _BV(CS02);
#else
#    error "Timer prescaler value is not valid"
#endif

#if defined(__AVR_ATmega32A__)
    // Timer0 CTC mode
    TCCR0 = _BV(WGM01) | prescaler;

    OCR0  = TIMER_RAW_TOP;
    TIMSK = _BV(OCIE0);
#elif defined(__AVR_ATtiny85__)
    // Timer0 CTC mode
    TCCR0A = _BV(WGM01);
    TCCR0B = prescaler;

    OCR0A = TIMER_RAW_TOP;
    TIMSK = _BV(OCIE0A);
#else
    // Timer0 CTC mode
    TCCR0A = _BV(WGM01);
    TCCR0B = prescaler;

    OCR0A  = TIMER_RAW_TOP;
    TIMSK0 = _BV(OCIE0A);
#endif
#ifdef SPLIT_KEY_ORDER
#    if !defined(SPLIT_MATRIX_NOTIFY) || !defined(MATRIX_IDLE_COL2ROW) || defined(AUDIO_ENABLE) || defined(BACKLIGHT_ENABLE) || defined(SLEEP_LED_ENABLE)
#        error "SPLIT_KEY_ORDER needs the AVR notifier, idle matrix and exclusive Timer3"
#    endif
    // Free running (64 us per count), with no interrupts. Timer0 can lose
    // compare ticks while RGB or serial holds interrupts off.
    TCCR3B = _BV(CS32) | _BV(CS30);
#endif
}

/** \brief timer clear
 *
 * FIXME: needs doc
 */
inline void timer_clear(void) {
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        timer_count = 0;
    }
}

/** \brief timer save
 *
 * Set saved_ms to current time.
 */
void timer_save(void) {
    saved_ms = timer_read32();
}

/** \brief timer restore
 *
 * Set timer_count to saved_ms
 */
void timer_restore(void) {
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        timer_count = saved_ms;
    }
}

/** \brief timer read
 *
 * FIXME: needs doc
 */
inline uint16_t timer_read(void) {
#ifdef AVR_TIMER_FAST_ISR
    uint8_t low, high;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        const volatile uint8_t *const bytes = (const volatile uint8_t *)&timer_count;
        low = bytes[0];
        high = bytes[1];
    }
    return (uint16_t)high << 8 | low;
#else
    uint32_t t;

    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        t = timer_count;
    }

    return (t & 0xFFFF);
#endif
}

/** \brief timer read32
 *
 * FIXME: needs doc
 */
inline uint32_t timer_read32(void) {
    uint32_t t;

    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        t = timer_count;
    }

    return t;
}

// excecuted once per 1ms.(excess for just timer count?)
#ifndef __AVR_ATmega32A__
#    define TIMER_INTERRUPT_VECTOR TIMER0_COMPA_vect
#else
#    define TIMER_INTERRUPT_VECTOR TIMER0_COMP_vect
#endif
#if defined(KEYBOARD_IDLE_FAST_IO) && (!defined(AVR_TIMER_FAST_ISR) || !defined(__AVR_ATmega32U4__) || !defined(KEYBOARD_IDLE_SCHEDULER) || !defined(SPLIT_MATRIX_NOTIFY))
#    error "KEYBOARD_IDLE_FAST_IO requires the ATmega32U4 split idle scheduler and fast timer ISR"
#endif

#ifdef AVR_TIMER_FAST_ISR
#    ifdef KEYBOARD_IDLE_FAST_IO
// The scheduler owns GPIOR0; this non-nested ISR owns GPIOR1 and GPIOR2.
#        define TIMER_SAVE_CONTEXT "out %[scratch], r24\n\t" "in r24, __SREG__\n\t" "out %[status], r24\n\t"
#        define TIMER_RESTORE_CONTEXT "in r24, %[status]\n\t" "out __SREG__, r24\n\t" "in r24, %[scratch]\n\t"
#        define TIMER_CONTEXT_REGS [scratch] "I" (_SFR_IO_ADDR(GPIOR1)), [status] "I" (_SFR_IO_ADDR(GPIOR2))
#    else
#        define TIMER_SAVE_CONTEXT "push r24\n\t" "in r24, __SREG__\n\t" "push r24\n\t"
#        define TIMER_RESTORE_CONTEXT "pop r24\n\t" "out __SREG__, r24\n\t" "pop r24\n\t"
#        define TIMER_CONTEXT_REGS
#    endif
ISR(TIMER_INTERRUPT_VECTOR, ISR_NAKED) {
    // The timer configuration is unchanged. Carry only on wrap; preserve
    // every register and keep the four-byte increment atomic.
    asm volatile(
        TIMER_SAVE_CONTEXT
        "lds r24, timer_count\n\t"
        "inc r24\n\t"
        "sts timer_count, r24\n\t"
        "brne 1f\n\t"
        "lds r24, timer_count+1\n\t"
        "inc r24\n\t"
        "sts timer_count+1, r24\n\t"
        "brne 1f\n\t"
        "lds r24, timer_count+2\n\t"
        "inc r24\n\t"
        "sts timer_count+2, r24\n\t"
        "brne 1f\n\t"
        "lds r24, timer_count+3\n\t"
        "inc r24\n\t"
        "sts timer_count+3, r24\n\t"
        "1:\n\t"
        TIMER_RESTORE_CONTEXT
        "reti\n\t"
        :: TIMER_CONTEXT_REGS : "memory");
}
#    undef TIMER_CONTEXT_REGS
#    undef TIMER_RESTORE_CONTEXT
#    undef TIMER_SAVE_CONTEXT
#else
ISR(TIMER_INTERRUPT_VECTOR, ISR_NOBLOCK) {
    timer_count++;
}
#endif
