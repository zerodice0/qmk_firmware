// SPDX-License-Identifier: GPL-2.0-or-later

#include <avr/io.h>

.section .vectors,"ax",@progbits
.global __vectors
.type __vectors, @function
__vectors:
    jmp __init

    // An unhandled vector takes the same reset path as avr-libc's default.
    .irp n,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21
        .weak __vector_\n
        .set __vector_\n, __vectors
        jmp __vector_\n
    .endr
.size __vectors, .-__vectors

// A new ISR beyond TIMER0_COMPA_vect (21), or a custom BADISR_vect, must fail to link.
.irp n,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,default
    .global __vector_\n
    .set __vector_\n, 0
.endr

.section .init0,"ax",@progbits
.global __init
__init:

.weak __stack
.set __stack, RAMEND

.section .init2,"ax",@progbits
    clr r1
    out _SFR_IO_ADDR(SREG), r1
    ldi r28, lo8(__stack)
    ldi r29, hi8(__stack)
    out _SFR_IO_ADDR(SPH), r29
    out _SFR_IO_ADDR(SPL), r28

// The standard linker script still keeps all the intervening .init sections.
.section .init9,"ax",@progbits
    call main
    cli
.Lhalt:
    rjmp .Lhalt
