// SPDX-License-Identifier: GPL-2.0-or-later
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "avr_ioport.h"
#include "avr_usb.h"
#include "sim_avr.h"
#include "sim_core.h"

extern char **environ;

enum { LEFT, RIGHT, SIDES };
enum { UP, DOWN, DIRECTIONS };
enum { MATRIX, REPORT, TARGETS };
enum { ROWS = 5, COLS = 6, REPORT_SIZE = 8, LED_BYTES = 34 * 3 };
enum { HZ = 16000000, US = HZ / 1000000, MS = HZ / 1000, FLASH_SIZE = 32768 };
enum { INPUT_SAMPLES = 100, LED_SAMPLES = 16, CPU_SECONDS = 2, BOOT = 750 * MS };
enum { FULL_FRAME_MS = 1020 }; // The 1000 ms refresh interval plus one frame.
enum { RGB_RENDERING = 1 }; // QMK rgb_task_states; STARTING latches g_rgb_timer first.
#define NEVER UINT64_MAX

enum { PORT_B, PORT_C, PORT_D, PORT_E, PORT_F, PORTS };
typedef struct { uint8_t port, bit; } Pin;
#define PIN(port, bit) { PORT_##port, bit }
static const Pin rows[SIDES][ROWS] = {
    { PIN(B, 1), PIN(F, 0), PIN(F, 5), PIN(B, 4), PIN(D, 7) },
    { PIN(B, 1), PIN(F, 0), PIN(F, 5), PIN(B, 4), PIN(B, 5) },
};
static const Pin cols[SIDES][COLS] = {
    { PIN(F, 1), PIN(F, 4), PIN(B, 5), PIN(C, 7), PIN(D, 4), PIN(D, 6) },
    { PIN(D, 4), PIN(D, 6), PIN(D, 7), PIN(C, 7), PIN(F, 1), PIN(F, 4) },
};
static const Pin wire_pin = PIN(D, 0), hand_pin = PIN(D, 5), led_pin = PIN(E, 6);
static const uint8_t pin_addr[PORTS] = { 0x23, 0x26, 0x29, 0x2c, 0x2f }; // PINx, DDRx, PORTx
static const char *const side_name[] = { "left", "right" };
static const char *const target_name[] = { "matrix", "HID" };
static const unsigned effects[] = { 0, 1, 7, 12 };
#define EFFECTS (sizeof(effects) / sizeof(effects[0]))
typedef struct { unsigned side, row, col; } Key;
static const Key input_key[] = { {LEFT, 2, 1}, {RIGHT, 2, 5} }; // A, H
static const uint8_t usage[] = { 0x04, 0x0b };

typedef struct {
    uint16_t matrix, raw, rgb, timer, rgb_state, report, split;
    uint16_t clock, tick_vector, wire_vector, pulse_start, pulse_end;
    uint16_t request_start, request_end, ws_start, ws_end, sender_start, sender_end;
    uint16_t usb_state, usb_idle_state, led_status, watchdog_vector;
    uint16_t order_cooked, order_link_at, rgb_task, shmem;
    uint8_t image[FLASH_SIZE + 1];
    size_t size;
} Firmware;

typedef struct {
    uint8_t value[LED_BYTES], phase[LED_SAMPLES][LED_BYTES];
    unsigned samples, frames;
    uint64_t last, max_gap, full_gap;
    bool bad_state, changed;
} LedResult;

typedef struct {
    bool high;
    unsigned bits;
    uint64_t rise, fall, full_at;
    uint8_t clock[4], data[LED_BYTES];
    unsigned frames;
    bool discard_first, phase_rendered, clock_overridden;
    uint8_t latched[LED_BYTES];
    LedResult *result;
} Strip;

typedef enum { WIRE_FLOAT, WIRE_LOW, WIRE_HIGH } WireDrive;

typedef struct {
    avr_t *avr;
    avr_irq_t *port_irqs[PORTS];
    avr_ioport_external_t external[PORTS];
    unsigned side, resets, watchdog_resets, rate;
    uint64_t wake_at, reset_at, active, next_release;
    unsigned tick_entries, wire_entries;
    uint64_t release[COLS];
    uint8_t contacts[ROWS], low;
    WireDrive wire_new;
    bool sleeping, dirty, led_dirty, wire_pending, wire_notify, wire_data;
    bool gate_timer0;
    uint8_t saved_timer0_mask;
    unsigned wdt_entries;
    Strip strip;
} Board;

typedef struct {
    unsigned edges[SIDES][TARGETS][DIRECTIONS], other;
    bool last[SIDES][TARGETS];
    uint64_t contact_at[SIDES][DIRECTIONS], max_delay[SIDES][TARGETS][DIRECTIONS];
} DualInput;

typedef struct OrderTrial OrderTrial;

typedef struct {
    Board board[SIDES];
    const Firmware *fw;
    unsigned master, rc, effect;
    WireDrive wire_drive[SIDES];
    bool cut, wire_level[SIDES], capture_led, controlled_phase;
    bool fault_wire, wire_hold_low, force_collision, collision_armed, suppress_notify;
    bool drop_reply, contending;
    uint64_t collision_until, wire_rise[SIDES], contention_start, contention_max, contention_total;
    unsigned drop_notifications, dropped_notifications, overlap, master_starts, ws_collisions, wire_rise_delay;
    unsigned frame_loss, dropped_replies, passive_rises, active_rises;
    uint32_t fault_rng;
    DualInput *dual;
    OrderTrial *order;
    uint64_t measure_start, measure_end;
    uint32_t rng, bounce_rng;
} Bench;

typedef struct {
    Key key;
    bool down, contact, last[TARGETS];
    unsigned transitions, edges[TARGETS], errors[TARGETS];
    uint64_t start, next, final, first[TARGETS];
} Trial;

typedef struct {
    uint8_t allowed[SIDES][ROWS], prev[SIDES * ROWS];
    unsigned rises[2], falls[2], raw, cooked;
    Key keys[2];
} Ghost;

typedef struct {
    uint64_t total, max;
    unsigned count, missing, wrong_edges, unexpected;
} Samples;

typedef struct {
    Samples input[SIDES][2][SIDES][DIRECTIONS][TARGETS]; // master, bounce, physical key, edge, sensor
    double active[EFFECTS][2][SIDES];
    LedResult led[EFFECTS][2][SIDES];
    double link[SIDES][DIRECTIONS];
} Results;

static void fail(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));
static void fail(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    fputs("iris-sim: ", stderr);
    vfprintf(stderr, fmt, args);
    fputc('\n', stderr);
    va_end(args);
    exit(EXIT_FAILURE);
}

static void wait_child(pid_t pid, const char *command)
{
    int status;
    pid_t result;
    do { result = waitpid(pid, &status, 0); } while (result < 0 && errno == EINTR);
    if (result != pid || !WIFEXITED(status) || WEXITSTATUS(status)) fail("%s failed", command);
}

static void load_firmware(Firmware *fw, char *elf, const char *build)
{
    char *nm_args[] = { "avr-nm", "-S", "--defined-only", "--", elf, NULL };
    int p[2];
    if (pipe(p) < 0) fail("pipe: %s", strerror(errno));
    posix_spawn_file_actions_t actions;
    int err = posix_spawn_file_actions_init(&actions);
    if (!err) err = posix_spawn_file_actions_addclose(&actions, p[0]);
    if (!err) err = posix_spawn_file_actions_adddup2(&actions, p[1], STDOUT_FILENO);
    if (!err) err = posix_spawn_file_actions_addclose(&actions, p[1]);
    pid_t child;
    if (!err) err = posix_spawnp(&child, nm_args[0], &actions, NULL, nm_args, environ);
    if (err) fail("%s: %s", nm_args[0], strerror(err));
    posix_spawn_file_actions_destroy(&actions);
    close(p[1]);
    FILE *names = fdopen(p[0], "r");
    if (!names) fail("fdopen: %s", strerror(errno));

    const struct { const char *name; unsigned size; uint16_t *out; } symbols[] = {
        { "matrix", ROWS * SIDES, &fw->matrix }, { "raw_matrix", ROWS * SIDES, &fw->raw },
        { "rgb_matrix_config", 8, &fw->rgb }, { "g_rgb_timer", 4, &fw->timer },
        { "rgb_task_state", 1, &fw->rgb_state },
        { "keyboard_report_sent", REPORT_SIZE, &fw->report }, { "split_config", 2, &fw->split },
        { "timer_count", 4, &fw->clock },
    };
    char line[512], kind, name[256];
    unsigned address, size;
    while (fgets(line, sizeof(line), names)) {
        if (sscanf(line, "%x %x %c %255s", &address, &size, &kind, name) != 4) continue;
        if (address < FLASH_SIZE && strchr("tT", kind)) {
            if (!strcmp(name, "__vector_21")) fw->tick_vector = address;
            if (!strcmp(name, "__vector_12")) fw->watchdog_vector = address;
            if (!strcmp(name, "__vector_1")) fw->wire_vector = address;
            if (!strcmp(name, "split_notify_serial_pulse")) {
                fw->pulse_start = address;
                fw->pulse_end = address + size;
            }
            if (!strcmp(name, "soft_serial_transaction")) {
                fw->request_start = address;
                fw->request_end = address + size;
            }
            if (!strcmp(name, "od_send")) {
                fw->sender_start = address;
                fw->sender_end = address + size;
            }
            if (!strcmp(name, "rgb_matrix_task")) fw->rgb_task = address;
            if (!strcmp(name, "ws2812_flush")) {
                fw->ws_start = address;
                fw->ws_end = address + size;
            }
        }
        if (address < 0x800100 || address > 0x800aff || size > 0x800b00 - address ||
            !strchr("bBdD", kind)) continue;
        if (!strcmp(name, "USB_DeviceState")) fw->usb_state = address - 0x800000;
        if (!strcmp(name, "idle_usb_state")) fw->usb_idle_state = address - 0x800000;
        if (!strcmp(name, "order_cooked")) fw->order_cooked = address - 0x800000;
        if (!strcmp(name, "split_key_order_link_at")) fw->order_link_at = address - 0x800000;
        if (!strcmp(name, "split_shmem")) fw->shmem = address - 0x800000;
        if (!strncmp(name, "last_led_status.", sizeof("last_led_status.") - 1)) fw->led_status = address - 0x800000;
        for (unsigned i = 0; i < sizeof(symbols) / sizeof(symbols[0]); ++i)
            if (size == symbols[i].size && !strcmp(name, symbols[i].name))
                *symbols[i].out = address - 0x800000;
    }
    fclose(names);
    wait_child(child, nm_args[0]);
    for (unsigned i = 0; i < sizeof(symbols) / sizeof(symbols[0]); ++i)
        if (!*symbols[i].out) fail("%s: missing %s SRAM symbol (%u bytes)", elf, symbols[i].name, symbols[i].size);

    char path[strlen(build) + sizeof("/.flash.XXXXXX")];
    snprintf(path, sizeof(path), "%s/.flash.XXXXXX", build);
    int fd = mkstemp(path);
    if (fd < 0) fail("%s: %s", path, strerror(errno));
    // Copy load addresses so the image includes initializers for SRAM (.data).
    char *copy_args[] = { "avr-objcopy", "-j", ".text", "-j", ".data", "-O", "binary", "--", elf, path, NULL };
    err = posix_spawnp(&child, copy_args[0], NULL, NULL, copy_args, environ);
    if (err) {
        unlink(path);
        fail("%s: %s", copy_args[0], strerror(err));
    }
    int status;
    pid_t done;
    do { done = waitpid(child, &status, 0); } while (done < 0 && errno == EINTR);
    // avr-objcopy may replace the output file rather than reusing the inode.
    close(fd);
    FILE *flash = fopen(path, "rb");
    unlink(path);
    if (done != child || !WIFEXITED(status) || WEXITSTATUS(status) || !flash)
        fail("could not extract flash image from %s", elf);
    fw->size = fread(fw->image, 1, sizeof(fw->image), flash);
    bool valid = !ferror(flash) && fw->size && fw->size <= FLASH_SIZE;
    fclose(flash);
    if (!valid) fail("%s: invalid ATmega32U4 flash size (%zu)", elf, fw->size);
}

static uint32_t random_range(uint32_t *rng, uint32_t low, uint32_t high)
{
    uint32_t x = *rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *rng = x;
    return low + x % (high - low + 1);
}

static bool output_low(const Board *board, Pin pin)
{
    const uint8_t *data = board->avr->data + pin_addr[pin.port];
    return ((data[1] & ~data[2]) >> pin.bit) & 1;
}

static void drive(Board *board, Pin pin, bool high)
{
    avr_ioport_external_t *port = &board->external[pin.port];
    uint8_t mask = 1u << pin.bit;
    port->mask |= mask;
    if (high) port->value |= mask;
    else port->value &= ~mask;
    // Persist the external value across unrelated PORT/DDR writes.
    if (avr_ioctl(board->avr, AVR_IOCTL_IOPORT_SET_EXTERNAL('B' + pin.port), port) < 0)
        fail("cannot drive P%c%u", 'B' + pin.port, pin.bit);
    if (!(board->avr->data[pin_addr[pin.port] + 1] & mask))
        avr_raise_irq(board->port_irqs[pin.port] + pin.bit, high);
}

static void dirty_port(avr_irq_t *irq, uint32_t value, void *param)
{
    (void)irq;
    (void)value;
    *(bool *)param = true;
}

static void lockstep_run(avr_t *avr)
{
    Board *board = avr->custom.data;
    if (!board->sleeping) {
        if (avr->state != cpu_Running || avr->flash[avr->pc] != 0x88 || avr->flash[avr->pc + 1] != 0x95) {
            avr_callback_run_raw(avr);
            return;
        }
        avr->pc = avr_run_one(avr); // SLEEP: do not let the raw callback fast-forward.
        board->sleeping = avr->state == cpu_Sleeping;
        // simavr keeps Timer0 running in Power-down. During the USB test,
        // mask its IRQ until a real wake source (INT0, USB or WDT) intervenes.
        if (board->gate_timer0 && board->sleeping && (avr->data[0x53] & 0x0e) == 4) {
            board->saved_timer0_mask = avr->data[0x6e]; // SMCR / TIMSK0
            avr->data[0x6e] = 0;
        }
        avr_cycle_timer_process(avr);
        if (!board->sleeping && avr->interrupt_state) avr_service_interrupts(avr);
        return;
    }
    avr_cycle_timer_process(avr);
    if (avr->state == cpu_Sleeping) {
        ++avr->cycle;
        return;
    }
    // Idle wake-up adds four cycles, independently of normal vector-entry cost.
    if (!board->wake_at) board->wake_at = avr->cycle + 4;
    if (avr->cycle < board->wake_at) {
        ++avr->cycle;
        return;
    }
    board->sleeping = false;
    board->wake_at = 0;
    if (board->saved_timer0_mask) {
        avr->data[0x6e] = board->saved_timer0_mask;
        board->saved_timer0_mask = 0;
    }
    if (avr->interrupt_state) avr_service_interrupts(avr);
    avr_callback_run_raw(avr);
}

// Pinned simavr latches external interrupt flags but does not implement EIFR W1C.
static void clear_extint_flags(avr_t *avr, avr_io_addr_t address, uint8_t flags, void *unused)
{
    (void)unused;
    for (unsigned i = 0; i < avr->interrupts.vector_count; ++i) {
        avr_int_vector_t *v = avr->interrupts.vector[i];
        if (v->raised.reg == address && (flags & (v->raised.mask << v->raised.bit)))
            avr_clear_interrupt(avr, v);
    }
}

static void set_inputs(Bench *b, Board *board)
{
    for (unsigned c = 0; c < COLS; ++c) drive(board, cols[board->side][c], true);
    drive(board, hand_pin, board->side == LEFT);
    drive(board, wire_pin, b->wire_level[board->side]);
    if (avr_ioctl(board->avr, AVR_IOCTL_USB_VBUS, board->side == b->master ? board : NULL) < 0)
        fail("cannot set USB VBUS");
}

static void init(Bench *b, Firmware *fw, unsigned master, bool cut)
{
    *b = (Bench){ .fw = fw, .master = master, .cut = cut, .rc = 5 * US,
                  .wire_level = {true, true}, .rng = 0x49524953u, .bounce_rng = 0x424f554eu,
                  .fault_rng = 0x50443030u };
    for (unsigned side = 0; side < SIDES; ++side) {
        Board *board = &b->board[side];
        board->side = side;
        board->rate = 1000;
        board->next_release = NEVER;
        for (unsigned c = 0; c < COLS; ++c) board->release[c] = NEVER;
        avr_t *avr = board->avr = avr_make_mcu_by_name("atmega32u4");
        if (!avr || avr_init(avr)) fail("cannot initialize %s AVR", side_name[side]);
        avr_register_io_write(avr, 0x3c, clear_extint_flags, NULL); // EIFR data address
        avr->frequency = HZ;
        avr->run_cycle_limit = 1;
        avr->sleep = NULL;
        avr->custom.data = board;
        avr->run = lockstep_run;
        avr_loadcode(avr, fw->image, (uint32_t)fw->size, 0);
        for (unsigned port = 0; port < PORTS; ++port) {
            avr_irq_t *irqs = avr_io_getirq(avr, AVR_IOCTL_IOPORT_GETIRQ('B' + port), 0);
            if (!irqs) fail("missing PORT%c IRQs", 'B' + port);
            board->port_irqs[port] = irqs;
            if (port == PORT_C) continue; // No matrix rows, serial data or LED data.
            bool *dirty = port == PORT_E ? &board->led_dirty : &board->dirty;
            avr_irq_register_notify(irqs + IOPORT_IRQ_DIRECTION_ALL, dirty_port, dirty);
            avr_irq_register_notify(irqs + IOPORT_IRQ_REG_PORT, dirty_port, dirty);
        }
        set_inputs(b, board);
    }
}

static void destroy(Bench *b)
{
    for (unsigned i = 0; i < SIDES; ++i) {
        avr_terminate(b->board[i].avr);
        free(b->board[i].avr);
    }
}

static void update_columns(const Bench *b, Board *board, uint64_t now)
{
    unsigned side = board->side;
    uint8_t grounded = 0;
    for (unsigned r = 0; r < ROWS; ++r)
        if (board->contacts[r] && output_low(board, rows[side][r])) grounded |= board->contacts[r];
    board->next_release = NEVER;
    for (unsigned c = 0; c < COLS; ++c) {
        unsigned mask = 1u << c;
        uint64_t *release = &board->release[c];
        if (grounded & mask) {
            *release = NEVER;
            if (!(board->low & mask)) drive(board, cols[side][c], false);
            board->low |= mask;
        } else if (board->low & mask) {
            if (*release == NEVER) *release = now + b->rc;
            if (now >= *release) {
                *release = NEVER;
                board->low &= ~mask;
                drive(board, cols[side][c], true);
            }
        }
        if (*release < board->next_release) board->next_release = *release;
    }
}

static uint64_t wall_cycle(const Board *board)
{
    return board->rate == 1000 ? board->avr->cycle : board->avr->cycle * 1000 / board->rate;
}

static void publish_wire(Bench *b, uint64_t now)
{
    const unsigned remote = b->master ^ 1;
    for (unsigned s = 0; s < SIDES; ++s) {
        Board *board = &b->board[s];
        if (board->wire_pending && wall_cycle(board) <= now) {
            b->wire_drive[s] = board->wire_new;
            board->wire_pending = false;
            if (b->fault_wire && s == remote) {
                if (board->wire_new == WIRE_FLOAT) b->suppress_notify = false;
                if (board->wire_new == WIRE_LOW && board->wire_notify && b->drop_notifications) {
                    b->suppress_notify = true;
                    ++b->dropped_notifications;
                    --b->drop_notifications;
                }
                if (board->wire_new == WIRE_LOW && board->wire_notify && b->force_collision) b->collision_armed = true;
            }
            if (b->fault_wire && s == b->master && board->wire_new == WIRE_LOW &&
                board->avr->pc >= b->fw->request_start && board->avr->pc < b->fw->request_end) {
                ++b->master_starts;
                b->drop_reply = b->frame_loss && random_range(&b->fault_rng, 0, 100) < b->frame_loss;
                b->dropped_replies += b->drop_reply;
                uint32_t peer_pc = b->board[remote].avr->pc;
                b->ws_collisions += peer_pc >= b->fw->ws_start && peer_pc < b->fw->ws_end;
                if (b->collision_armed) {
                    // Extend a real slave alert only over the start of the
                    // master's break to exercise overlapping low drivers.
                    b->collision_until = now + 2 * US;
                    b->collision_armed = false;
                    b->force_collision = false;
                    ++b->overlap;
                }
            }
        }
    }
    const bool conflict = !b->cut && ((b->wire_drive[LEFT] == WIRE_HIGH && b->wire_drive[RIGHT] == WIRE_LOW) ||
                                      (b->wire_drive[RIGHT] == WIRE_HIGH && b->wire_drive[LEFT] == WIRE_LOW));
    if (conflict != b->contending) {
        b->contending = conflict;
        if (conflict) {
            b->contention_start = now;
        } else {
            const uint64_t span = now - b->contention_start;
            b->contention_total += span;
            if (span > b->contention_max) b->contention_max = span;
        }
    }
    // An active rise reaches the input threshold before release. Low wins
    // during contention; only the passive rise incurs the configured delay.
    for (unsigned s = 0; s < SIDES; ++s) {
        WireDrive peer = b->cut || (s == b->master && (b->suppress_notify || (b->drop_reply && b->board[remote].wire_data)))
                             ? WIRE_FLOAT : b->wire_drive[s ^ 1];
        const bool high = !(b->wire_hold_low || b->wire_drive[s] == WIRE_LOW ||
                            peer == WIRE_LOW || (!b->cut && now < b->collision_until));
        const bool active = high && (b->wire_drive[s] == WIRE_HIGH || peer == WIRE_HIGH);
        if (!high || active) b->wire_rise[s] = 0;
        if (high && !b->wire_level[s] && !active && b->wire_rise_delay) {
            if (!b->wire_rise[s]) b->wire_rise[s] = now + b->wire_rise_delay;
            if (now < b->wire_rise[s]) continue;
            b->wire_rise[s] = 0;
        }
        if (high != b->wire_level[s]) {
            if (high) {
                if (active) ++b->active_rises;
                else ++b->passive_rises;
            }
            b->wire_level[s] = high;
            drive(&b->board[s], wire_pin, high);
        }
    }
}

static bool black(const uint8_t *colors)
{
    for (unsigned i = 0; i < LED_BYTES; ++i)
        if (colors[i]) return false;
    return true;
}

static bool solid(const uint8_t *colors)
{
    if (!(colors[0] | colors[1] | colors[2])) return false;
    for (unsigned i = 3; i < LED_BYTES; i += 3)
        if (memcmp(colors, colors + i, 3)) return false;
    return true;
}

static void latch_frame(const Bench *b, Board *board)
{
    Strip *strip = &board->strip;
    if (!strip->bits || strip->bits > LED_BYTES * 8 || strip->bits % 24)
        fail("%s PE6: invalid LED frame length (%u bits)", side_name[board->side], strip->bits);
    LedResult *result = strip->result;
    uint64_t at = strip->fall + 50 * US;
    if (strip->bits == LED_BYTES * 8) {
        if (result && !b->controlled_phase && at - strip->full_at > result->full_gap) result->full_gap = at - strip->full_at;
        strip->full_at = at;
    } else if (!strip->frames) {
        fail("%s PE6: the first LED frame has %u bits, expected %u", side_name[board->side], strip->bits, LED_BYTES * 8);
    }
    memcpy(strip->latched, strip->data, strip->bits / 8);
    strip->bits = 0;
    ++strip->frames;
    if (!result) return;
    if (b->controlled_phase) {
        // A render may have been partially completed when phase control began.
        if (strip->discard_first) strip->discard_first = false;
        else if (strip->phase_rendered && result->samples < LED_SAMPLES) {
            memcpy(result->phase[result->samples], strip->latched, LED_BYTES);
            ++result->samples;
        }
        strip->phase_rendered = false;
        return;
    }
    if (at < b->measure_start || at >= b->measure_end) return;
    if (at - result->last > result->max_gap) result->max_gap = at - result->last;
    result->last = at;
    ++result->frames;
    if (b->effect <= 1) {
        result->bad_state |= memcmp(result->value, strip->latched, LED_BYTES) != 0;
    } else {
        result->bad_state |= black(strip->latched);
        result->changed |= memcmp(result->value, strip->latched, LED_BYTES) != 0;
    }
}

static void update_led(const Bench *b, Board *board, uint64_t now)
{
    Strip *strip = &board->strip;
    bool high = strip->high;
    if (board->led_dirty) {
        const uint8_t *data = board->avr->data + pin_addr[led_pin.port];
        high = ((data[1] & data[2]) >> led_pin.bit) & 1u;
        board->led_dirty = false;
    }
    if (!strip->high && strip->bits && now - strip->fall >= 50 * US) latch_frame(b, board);
    if (high == strip->high) return;
    strip->high = high;
    if (high) {
        if (strip->bits) {
            uint64_t period = now - strip->rise;
            // The AVR sender uses a C loop between bytes, with extra low cycles.
            if (period < 16 || period > (strip->bits % 8 ? 26u : 40u))
                fail("%s PE6: invalid LED bit period (%" PRIu64 " cycles)", side_name[board->side], period);
        }
        strip->rise = now;
    } else {
        uint64_t width = now - strip->rise;
        unsigned bit = strip->bits++;
        if (width < 4 || width > 16 || bit >= LED_BYTES * 8)
            fail("%s PE6: invalid LED bit %u (%" PRIu64 " cycles high)", side_name[board->side], bit, width);
        uint8_t *byte = &strip->data[bit / 8];
        *byte = (*byte << 1) | (width > 9);
        strip->fall = now;
    }
}

static const uint8_t *master_data(const Bench *b)
{
    return b->board[b->master].avr->data;
}

static bool has_matrix(const Bench *b, Key key)
{
    return (master_data(b)[b->fw->matrix + key.side * ROWS + key.row] >> key.col) & 1;
}

static unsigned report_count(const Bench *b, unsigned side)
{
    const uint8_t *report = master_data(b) + b->fw->report;
    unsigned count = 0;
    for (unsigned i = 2; i < REPORT_SIZE; ++i) count += report[i] == usage[side];
    return count;
}

static Trial start_trial(Bench *b, uint64_t start, unsigned side, bool down, bool bounce)
{
    Trial t = { .key = input_key[side], .down = down, .contact = down,
                .start = start, .next = start, .first = {NEVER, NEVER},
                .last = {has_matrix(b, input_key[side]), report_count(b, side) != 0} };
    if (bounce) {
        t.final = start + random_range(&b->bounce_rng, 200 * US, 3000 * US);
        t.transitions = 2 * random_range(&b->bounce_rng, 1, 5);
    }
    return t;
}

static void advance_contact(Bench *b, Trial *t, uint64_t now)
{
    Board *board = &b->board[t->key.side];
    while (now >= t->next) {
        unsigned mask = 1u << t->key.col;
        if (t->contact) board->contacts[t->key.row] |= mask;
        else board->contacts[t->key.row] &= ~mask;
        update_columns(b, board, t->next);
        if (!t->transitions) {
            t->next = NEVER;
            return;
        }
        t->contact = !t->contact;
        if (t->transitions == 1) t->next = t->final;
        else {
            uint32_t mean = (t->final - t->next) / t->transitions;
            t->next += random_range(&b->bounce_rng, mean / 2, mean + mean / 2);
        }
        --t->transitions;
    }
}

static void observe_trial(const Bench *b, Trial *t, uint64_t now)
{
    unsigned side = t->key.side;
    unsigned count = report_count(b, side);
    bool state[] = { has_matrix(b, t->key), count != 0 };
    unsigned row_index = side * ROWS + t->key.row;
    for (unsigned row = 0; row < SIDES * ROWS; ++row) {
        unsigned allowed = row == row_index ? 1u << t->key.col : 0;
        if (master_data(b)[b->fw->matrix + row] & ~allowed) {
            t->errors[MATRIX] = 1;
            break;
        }
    }
    const uint8_t *report = master_data(b) + b->fw->report;
    if (count > 1 || report[0]) t->errors[REPORT] = 1;
    for (unsigned i = 2; i < REPORT_SIZE; ++i)
        if (report[i] && report[i] != usage[side]) t->errors[REPORT] = 1;
    for (unsigned i = 0; i < TARGETS; ++i) {
        if (state[i] == t->last[i]) continue;
        t->last[i] = state[i];
        ++t->edges[i];
        if (state[i] == t->down && t->first[i] == NEVER && now >= t->start) t->first[i] = now - t->start;
    }
}

static void observe_dual(const Bench *b, DualInput *watch, uint64_t now)
{
    const uint8_t *report = master_data(b) + b->fw->report;
    if (report[0]) watch->other = 1;
    for (unsigned i = 2; i < REPORT_SIZE; ++i)
        if (report[i] && report[i] != usage[LEFT] && report[i] != usage[RIGHT]) watch->other = 1;
    for (unsigned s = 0; s < SIDES; ++s) {
        unsigned count = report_count(b, s);
        if (count > 1) watch->other = 1;
        const bool state[] = {has_matrix(b, input_key[s]), count != 0};
        for (unsigned k = 0; k < TARGETS; ++k) {
            if (state[k] == watch->last[s][k]) continue;
            watch->last[s][k] = state[k];
            const unsigned dir = state[k] ? DOWN : UP;
            ++watch->edges[s][k][dir];
            const uint64_t delay = now - watch->contact_at[s][dir];
            if (delay > watch->max_delay[s][k][dir]) watch->max_delay[s][k][dir] = delay;
        }
    }
}

static void observe_ghost(const Bench *b, Ghost *g, const Board *board)
{
    for (unsigned r = 0; r < ROWS; ++r)
        if (board->avr->data[b->fw->raw + r] & ~g->allowed[board->side][r]) g->raw = 1;
    if (board->side != b->master) return;
    const uint8_t *matrix = master_data(b) + b->fw->matrix;
    if (!memcmp(matrix, g->prev, sizeof(g->prev))) return;
    for (unsigned s = 0; s < SIDES; ++s)
        for (unsigned r = 0; r < ROWS; ++r)
            if (matrix[s * ROWS + r] & ~g->allowed[s][r]) g->cooked = 1;
    for (unsigned i = 0; i < 2; ++i) {
        Key k = g->keys[i];
        unsigned mask = 1u << k.col, r = k.side * ROWS + k.row;
        if ((matrix[r] ^ g->prev[r]) & mask) {
            if (matrix[r] & mask) ++g->rises[i];
            else ++g->falls[i];
        }
    }
    memcpy(g->prev, matrix, sizeof(g->prev));
}

static void control_phase(const Bench *b, Board *board)
{
    Strip *strip = &board->strip;
    uint8_t *ram = board->avr->data;
    bool rendering = ram[b->fw->rgb_state] == RGB_RENDERING;
    uint8_t *timer = ram + b->fw->timer;
    // Use state transitions rather than function addresses (LTO can inline the renderer).
    if (!rendering && strip->clock_overridden) {
        memcpy(timer, strip->clock, sizeof(strip->clock));
        strip->clock_overridden = false;
    } else if (rendering && !strip->clock_overridden && strip->result->samples < LED_SAMPLES) {
        strip->clock_overridden = true;
        strip->phase_rendered = true;
        memcpy(strip->clock, timer, sizeof(strip->clock));
        // Give the discarded frame its own phase: identical frames need not be sent again.
        uint32_t phase = strip->discard_first ? 363 : 500 + strip->result->samples * 137;
        for (unsigned i = 0; i < sizeof(strip->clock); ++i) timer[i] = phase >> (8 * i);
    }
}

static void observe_order(Bench *b, Board *board, uint64_t now);

static void run_to(Bench *b, uint64_t stop, Trial *trial, Ghost *ghost)
{
    Board *left = &b->board[LEFT], *right = &b->board[RIGHT];
    for (;;) {
        Board *board = wall_cycle(left) <= wall_cycle(right) ? left : right;
        avr_t *avr = board->avr;
        uint64_t now = wall_cycle(board), cycle = avr->cycle;
        if (now >= stop) return;
        // Publish at the instruction boundary before the peer's next eligible step.
        if (left->wire_pending || right->wire_pending || (b->collision_until && now >= b->collision_until) ||
            (b->wire_rise[LEFT] && now >= b->wire_rise[LEFT]) || (b->wire_rise[RIGHT] && now >= b->wire_rise[RIGHT])) {
            if (now >= b->collision_until) b->collision_until = 0;
            publish_wire(b, now);
        }
        if (trial && trial->key.side == board->side && now >= trial->next) advance_contact(b, trial, now);
        if (b->order) observe_order(b, board, now);
        if (now >= board->next_release) update_columns(b, board, now);
        bool active = !board->sleeping && avr->state == cpu_Running;
        if (b->controlled_phase) control_phase(b, board);
        if (active && now >= b->measure_start && now < b->measure_end) {
            board->tick_entries += avr->pc == b->fw->tick_vector;
            board->wire_entries += avr->pc == b->fw->wire_vector;
        }
        if (active && avr->pc == b->fw->watchdog_vector) ++board->wdt_entries;
        int state = avr_run(avr);
        if (avr->pc == avr->reset_pc) {
            ++board->resets;
            board->watchdog_resets += (avr->data[0x54] >> 3) & 1u; // MCUSR.WDRF
            board->reset_at = now;
            board->sleeping = false;
            board->wake_at = 0;
            board->wire_new = WIRE_FLOAT;
            board->wire_data = false;
            board->wire_pending = true;
            board->low = 0;
            board->next_release = NEVER;
            for (unsigned c = 0; c < COLS; ++c) board->release[c] = NEVER;
            set_inputs(b, board);
            if (avr->cycle <= cycle) avr->cycle = cycle + 1;
        }
        uint64_t end = wall_cycle(board);
        if ((state != cpu_Running && state != cpu_Sleeping) || avr->cycle <= cycle)
            fail("%s AVR stalled: state=%d pc=%04x cycle=%" PRIu64, side_name[board->side], state, avr->pc, now);
        if (active && now < b->measure_end && end > b->measure_start) {
            uint64_t begin = now < b->measure_start ? b->measure_start : now;
            board->active += (end < b->measure_end ? end : b->measure_end) - begin;
        }
        if (board->dirty) {
            update_columns(b, board, end);
            const WireDrive wire = !(avr->data[0x2a] & 1) ? WIRE_FLOAT : avr->data[0x2b] & 1 ? WIRE_HIGH : WIRE_LOW;
            if (wire != board->wire_new) {
                if (wire == WIRE_LOW) {
                    board->wire_notify = avr->pc >= b->fw->pulse_start && avr->pc < b->fw->pulse_end;
                    board->wire_data = avr->pc >= b->fw->sender_start && avr->pc < b->fw->sender_end;
                }
                board->wire_new = wire;
                board->wire_pending = true;
            }
            board->dirty = false;
        }
        if (b->capture_led && (board->led_dirty || (!board->strip.high && board->strip.bits && end - board->strip.fall >= 50 * US)))
            update_led(b, board, end);
        if (trial && board->side == b->master) observe_trial(b, trial, end);
        if (ghost) observe_ghost(b, ghost, board);
        if (b->dual && board->side == b->master) observe_dual(b, b->dual, end);
    }
}

static bool check_trial(const Bench *b, const Trial *trial, const char *scenario)
{
    bool ok = true;
    for (unsigned i = 0; i < TARGETS; ++i) {
        if (trial->first[i] == NEVER || trial->edges[i] != 1 || trial->last[i] != trial->down || trial->errors[i]) {
            printf("  FAIL %s master=%s key=%s %s %s: %s, %u edges, unexpected=%u\n",
                   scenario, side_name[b->master], side_name[trial->key.side], trial->down ? "press" : "release",
                   target_name[i], trial->first[i] == NEVER ? "missing" : "observed", trial->edges[i], trial->errors[i]);
            ok = false;
        }
    }
    return ok;
}

static bool check_roles(const Bench *b)
{
    const uint8_t *master = master_data(b) + b->fw->split;
    const uint8_t *slave = b->board[b->master ^ 1].avr->data + b->fw->split;
    bool ok = master[0] == 1 && master[1] == (b->master == LEFT) && slave[0] == 0 && slave[1] == (b->master == RIGHT);
    if (!ok)
        printf("  FAIL %s master role: master=%u/%u slave=%u/%u (master/left)\n",
               side_name[b->master], master[0], master[1], slave[0], slave[1]);
    return ok;
}

static bool resets_expected(const Bench *b, unsigned watchdog_resets)
{
    const Board *master = &b->board[b->master], *slave = &b->board[b->master ^ 1];
    bool ok = !master->resets && slave->resets == watchdog_resets && slave->watchdog_resets == watchdog_resets;
    if (!ok)
        printf("  FAIL %s master: master resets=%u, slave resets=%u (watchdog=%u, expected=%u)\n",
               side_name[b->master], master->resets, slave->resets, slave->watchdog_resets, watchdog_resets);
    return ok;
}

static bool input_check(Firmware *fw, unsigned master, bool bounce, Results *results)
{
    Bench b;
    init(&b, fw, master, false);
    uint64_t now = BOOT;
    run_to(&b, now, NULL, NULL);
    bool ok = check_roles(&b);
    for (unsigned i = 0; i < INPUT_SAMPLES; ++i) {
        unsigned first = random_range(&b.rng, LEFT, RIGHT);
        for (unsigned j = 0; j < SIDES; ++j) {
            unsigned side = first ^ j;
            for (int down = DOWN; down >= UP; --down) {
                Trial t = start_trial(&b, now, side, down, bounce);
                now += random_range(&b.rng, 19 * MS, 35 * MS);
                run_to(&b, now, &t, NULL);
                for (unsigned k = 0; k < TARGETS; ++k) {
                    Samples *s = &results->input[master][bounce][side][down][k];
                    if (t.first[k] == NEVER || t.last[k] != t.down) ++s->missing;
                    if (t.edges[k] > 1) s->wrong_edges += t.edges[k] - 1;
                    s->unexpected += t.errors[k];
                    if (t.first[k] != NEVER) {
                        ++s->count;
                        s->total += t.first[k];
                        if (t.first[k] > s->max) s->max = t.first[k];
                    }
                }
            }
        }
    }
    ok &= resets_expected(&b, 0);
    printf("  %s master %s: %u press/release pairs per half (matrix + HID)\n",
           side_name[master], bounce ? "bounce" : "normal", INPUT_SAMPLES);
    for (unsigned side = 0; side < SIDES; ++side)
        for (unsigned dir = 0; dir < DIRECTIONS; ++dir)
            for (unsigned k = 0; k < TARGETS; ++k) {
                const Samples *s = &results->input[master][bounce][side][dir][k];
                if (s->missing || s->wrong_edges || s->unexpected) {
                    printf("  FAIL %s %s %s: missing=%u extra edges=%u unexpected=%u\n",
                           side_name[side], dir == DOWN ? "press" : "release", target_name[k],
                           s->missing, s->wrong_edges, s->unexpected);
                    ok = false;
                }
            }
    destroy(&b);
    return ok;
}

static bool ghost_check(Firmware *fw, unsigned rc_us)
{
    enum { REPEATS = 12 };
    const Key cases[][2] = {
        { input_key[LEFT], input_key[RIGHT] },
        { input_key[LEFT], {LEFT, 3, 1} },
        { input_key[RIGHT], {RIGHT, 3, 5} },
    };
    Bench b;
    init(&b, fw, LEFT, false);
    b.rc = rc_us * US;
    uint64_t now = BOOT;
    run_to(&b, now, NULL, NULL);
    bool ok = true;
    for (unsigned c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c) {
        Ghost g = { .keys = {cases[c][0], cases[c][1]} };
        memcpy(g.prev, master_data(&b) + fw->matrix, sizeof(g.prev));
        for (unsigned i = 0; i < 2; ++i) {
            Key key = g.keys[i];
            g.allowed[key.side][key.row] |= 1u << key.col;
        }
        bool settled = true;
        for (unsigned i = 0; i < REPEATS; ++i) {
            for (int down = DOWN; down >= UP; --down) {
                uint8_t empty[SIDES][ROWS] = {{0}};
                uint8_t (*contacts)[ROWS] = down ? g.allowed : empty;
                for (unsigned s = 0; s < SIDES; ++s) {
                    memcpy(b.board[s].contacts, contacts[s], ROWS);
                    update_columns(&b, &b.board[s], now);
                }
                now += random_range(&b.rng, 19 * MS, 29 * MS);
                run_to(&b, now, NULL, &g);
                settled &= !memcmp(g.prev, contacts, sizeof(g.prev));
            }
        }
        bool passed = settled && !g.raw && !g.cooked;
        for (unsigned i = 0; i < 2; ++i) passed &= g.rises[i] == REPEATS && g.falls[i] == REPEATS;
        printf("  %s ghost %2u us %-19s raw=%u matrix=%u, edges=%u/%u + %u/%u\n", passed ? "PASS" : "FAIL",
               rc_us, c == 0 ? "simultaneous split" : c == 1 ? "left adjacent rows" : "right adjacent rows",
               g.raw, g.cooked, g.rises[0], g.falls[0], g.rises[1], g.falls[1]);
        ok &= passed;
    }
    ok &= resets_expected(&b, 0);
    destroy(&b);
    return ok;
}

static bool tap(Bench *b, unsigned side, uint64_t start, const char *scenario)
{
    Trial down = start_trial(b, start, side, true, false);
    run_to(b, start + 36 * MS, &down, NULL);
    Trial up = start_trial(b, start + 36 * MS, side, false, false);
    run_to(b, start + 72 * MS, &up, NULL);
    bool ok = check_trial(b, &down, scenario);
    ok &= check_trial(b, &up, scenario);
    return ok;
}

static bool link_check(Firmware *fw, unsigned master, bool boot_cut, Results *results)
{
    Bench b;
    init(&b, fw, master, boot_cut);
    unsigned remote = master ^ 1;
    bool ok = true;
    uint64_t now;
    if (boot_cut) {
        now = 3800 * MS;
        run_to(&b, now, NULL, NULL);
        ok &= resets_expected(&b, 1);
        printf("  %s master boot cut: slave watchdog at %.2f ms\n", side_name[master], b.board[remote].reset_at / (double)MS);
        b.cut = false;
        publish_wire(&b, now);
        now += 600 * MS;
        run_to(&b, now, NULL, NULL);
    } else {
        run_to(&b, 1260 * MS, NULL, NULL);
        ok &= check_roles(&b);
        Trial held = start_trial(&b, 1260 * MS, remote, true, false);
        now = 1300 * MS;
        run_to(&b, now, &held, NULL);
        ok &= check_trial(&b, &held, "before link cut");

        Trial released = start_trial(&b, now, remote, false, false);
        released.next = NEVER; // Keep the physical contact closed throughout the cut.
        b.cut = true;
        publish_wire(&b, now);
        now += 150 * MS;
        run_to(&b, now, &released, NULL);
        ok &= check_trial(&b, &released, "held key release after link cut");
        ok &= tap(&b, master, now, "local key while link cut");
        now = 1800 * MS;
        run_to(&b, now, NULL, NULL);

        Trial restored = start_trial(&b, now, remote, true, false);
        restored.next = NEVER;
        b.cut = false;
        publish_wire(&b, now);
        now += 400 * MS;
        run_to(&b, now, &restored, NULL);
        ok &= check_trial(&b, &restored, "held key restore after reconnect");
        results->link[master][UP] = released.first[REPORT] == NEVER ? NAN : released.first[REPORT] / (double)MS;
        results->link[master][DOWN] = restored.first[REPORT] == NEVER ? NAN : restored.first[REPORT] / (double)MS;
        printf("  %s master link cut: held key release/restoration %.2f/%.2f ms\n",
               side_name[master], results->link[master][UP], results->link[master][DOWN]);

        Trial up = start_trial(&b, now, remote, false, false);
        now += 36 * MS;
        run_to(&b, now, &up, NULL);
        ok &= check_trial(&b, &up, "release after reconnect");
    }
    ok &= check_roles(&b);
    for (unsigned s = 0; s < SIDES; ++s) {
        ok &= tap(&b, s, now, "input after link recovery");
        now += 72 * MS;
    }
    ok &= resets_expected(&b, boot_cut ? 1 : 0);
    destroy(&b);
    return ok;
}

static void contact(Bench *b, Key k, bool down, uint64_t now)
{
    Board *board = &b->board[k.side];
    if (down) board->contacts[k.row] |= 1u << k.col;
    else board->contacts[k.row] &= ~(1u << k.col);
    update_columns(b, board, now);
}

static bool cpu_check_master(Firmware *fw, unsigned mode, bool typing, Results *results, unsigned master)
{
    Bench b;
    init(&b, fw, master, false);
    b.capture_led = true;
    b.effect = effects[mode];
    run_to(&b, BOOT, NULL, NULL);
    uint8_t *rgb = b.board[master].avr->data + fw->rgb;
    uint8_t requested;
    bool ok = true;
    if (!b.effect) {
        // MO(4) + RM_TOGG goes through QMK's real enable transition, including on the slave.
        const Key layer = {LEFT, 4, 5}, toggle = {LEFT, 0, 4};
        for (unsigned s = 0; s < SIDES; ++s) {
            if (!b.board[s].strip.frames || black(b.board[s].strip.latched)) {
                printf("  FAIL %s LEDs were not lit before the off transition\n", side_name[s]);
                ok = false;
            }
        }
        requested = *rgb & ~3u;
        contact(&b, layer, true, BOOT);
        run_to(&b, BOOT + 30 * MS, NULL, NULL);
        contact(&b, toggle, true, BOOT + 30 * MS);
        run_to(&b, BOOT + 60 * MS, NULL, NULL);
        contact(&b, toggle, false, BOOT + 60 * MS);
        contact(&b, layer, false, BOOT + 60 * MS);
    } else {
        requested = *rgb = (b.effect << 2) | 1u;
    }

    uint64_t first = 1250 * MS, end = first + CPU_SECONDS * HZ;
    run_to(&b, first, NULL, NULL);
    b.measure_start = first;
    b.measure_end = end;
    for (unsigned s = 0; s < SIDES; ++s) {
        Strip *strip = &b.board[s].strip;
        strip->result = &results->led[mode][typing][s];
        memcpy(strip->result->value, strip->latched, LED_BYTES);
        strip->result->last = first;
    }
    if (typing)
        for (unsigned i = 0; i < CPU_SECONDS * 10; ++i) {
            uint64_t start = first + i * 100 * MS + random_range(&b.rng, 0, 13 * MS);
            ok &= tap(&b, i & 1, start, "CPU typing");
        }
    run_to(&b, end, NULL, NULL);
    printf("  RGB %2u %-6s", b.effect, typing ? "typing" : "idle");
    for (unsigned s = 0; s < SIDES; ++s) {
        Board *board = &b.board[s];
        results->active[mode][typing][s] = 100.0 * board->active / (end - first);
        const double corrected = results->active[mode][typing][s] + 400.0 * (board->tick_entries + board->wire_entries) / (end - first);
        printf(" %s %.2f%%/%u frames (ISR corrected %.3f%%; tick=%u link=%u)", side_name[s], results->active[mode][typing][s],
               board->strip.result->frames, corrected, board->tick_entries, board->wire_entries);
    }
    puts("");
    for (unsigned s = 0; s < SIDES; ++s) {
        const Board *board = &b.board[s];
        LedResult *led = board->strip.result;
        if (board->avr->data[fw->rgb] != requested) {
            printf("  FAIL %s RGB mode did not sync: %#02x, expected %#02x\n",
                   side_name[s], board->avr->data[fw->rgb], requested);
            ok = false;
        }
        if (b.effect) {
            // Partial frames must not postpone the periodic repair of every LED.
            if (end - board->strip.full_at > led->full_gap) led->full_gap = end - board->strip.full_at;
            if (led->full_gap > FULL_FRAME_MS * MS) {
                printf("  FAIL %s RGB %u: %.1f ms without a full LED frame (limit %u)\n",
                       side_name[s], b.effect, led->full_gap / (double)MS, FULL_FRAME_MS);
                ok = false;
            }
        }
        if (b.effect <= 1) {
            bool valid = b.effect ? solid(led->value) : black(led->value);
            if (!board->strip.frames || led->bad_state || !valid) {
                printf("  FAIL %s RGB %u did not latch and retain the expected %s state\n",
                       side_name[s], b.effect, b.effect ? "lit" : "black");
                ok = false;
            }
        } else {
            if (end - led->last > led->max_gap) led->max_gap = end - led->last;
            if (led->bad_state || !led->changed || led->max_gap > 50 * MS) {
                printf("  FAIL %s RGB %u animation (changed=%u, black frame=%u, max gap=%.1f ms)\n",
                       side_name[s], b.effect, led->changed, led->bad_state, led->max_gap / (double)MS);
                ok = false;
            }
        }
    }
    if (b.effect > 1) {
        b.controlled_phase = true;
        for (unsigned s = 0; s < SIDES; ++s) b.board[s].strip.discard_first = true;
        // This window is separate from the CPU and frame-rate measurements.
        run_to(&b, end + (LED_SAMPLES + 2) * 25 * MS, NULL, NULL);
        for (unsigned s = 0; s < SIDES; ++s) {
            const LedResult *led = b.board[s].strip.result;
            if (led->samples != LED_SAMPLES) {
                printf("  FAIL %s RGB %u: %u/%u controlled phase frames\n", side_name[s], b.effect, led->samples, LED_SAMPLES);
                ok = false;
            }
        }
    }
    ok &= resets_expected(&b, 0);
    destroy(&b);
    return ok;
}

typedef struct { double mean, max; } Stats;

static Stats stats(const Samples *s)
{
    if (!s->count) return (Stats){ NAN, NAN };
    return (Stats){ s->total / (MS * (double)s->count), s->max / (double)MS };
}

static bool run_checks(Firmware *fw, Results *results)
{
    bool ok = true;
    for (unsigned master = 0; master < SIDES; ++master)
        for (unsigned bounce = 0; bounce < 2; ++bounce)
            ok &= input_check(fw, master, bounce, results);
    ok &= ghost_check(fw, 5);
    ok &= ghost_check(fw, 20);
    for (unsigned master = 0; master < SIDES; ++master) {
        ok &= link_check(fw, master, false, results);
        ok &= link_check(fw, master, true, results);
    }
    for (unsigned mode = 0; mode < EFFECTS; ++mode)
        for (unsigned typing = 0; typing < 2; ++typing)
            ok &= cpu_check_master(fw, mode, typing, results, LEFT);
    return ok;
}

static bool within(double value, double base, double absolute, double fraction)
{
    return value <= base + fmax(absolute, fraction * base) + 1e-9;
}

static bool compare(const Results *candidate, const Results *base, bool ordered)
{
    bool ok = true;
    puts("\nLatency (ms, base -> candidate; mean / max):");
    if (ordered) puts("  SPLIT_KEY_ORDER: master-key mean may increase by 1.50 ms; all other limits unchanged.");
    printf("  %-6s %-7s %-5s %-6s %21s %21s\n", "master", "contact", "key", "sensor", "press", "release");
    for (unsigned master = 0; master < SIDES; ++master)
        for (unsigned bounce = 0; bounce < 2; ++bounce)
            for (unsigned key = 0; key < SIDES; ++key)
                for (unsigned sensor = 0; sensor < TARGETS; ++sensor) {
                    printf("  %-6s %-7s %-5s %-6s", side_name[master], bounce ? "bounce" : "normal",
                           side_name[key], target_name[sensor]);
                    bool row_ok = true;
                    for (int dir = DOWN; dir >= UP; --dir) {
                        Stats c = stats(&candidate->input[master][bounce][key][dir][sensor]);
                        Stats b = stats(&base->input[master][bounce][key][dir][sensor]);
                        const bool master_order = ordered && key == master;
                        row_ok &= within(c.mean, b.mean, master_order ? 1.50 : 0.75, master_order ? 0 : .10) &&
                                  within(c.max, b.max, 1.75, .15);
                        printf("  %4.1f/%4.1f -> %4.1f/%4.1f", b.mean, b.max, c.mean, c.max);
                    }
                    printf("%s\n", row_ok ? "" : " FAIL");
                    ok &= row_ok;
                }
    for (unsigned master = 0; master < SIDES; ++master) {
        const double *c = candidate->link[master], *b = base->link[master];
        bool row_ok = within(c[UP], b[UP], 40, .25) && within(c[DOWN], b[DOWN], 60, .25);
        printf("  %s master link release/reconnect: %.1f/%.1f -> %.1f/%.1f ms%s\n",
               side_name[master], b[UP], b[DOWN], c[UP], c[DOWN], row_ok ? "" : " FAIL");
        ok &= row_ok;
    }

    puts("\nCPU and LED (base -> candidate; CPU active %, WS2812 frames):");
    printf("  %-4s %-6s %-5s %19s %17s   %s\n", "RGB", "load", "half", "active %", "frames", "LED comparison");
    for (unsigned mode = 0; mode < EFFECTS; ++mode)
        for (unsigned typing = 0; typing < 2; ++typing)
            for (unsigned s = 0; s < SIDES; ++s) {
                const LedResult *c = &candidate->led[mode][typing][s], *b = &base->led[mode][typing][s];
                double active = candidate->active[mode][typing][s], ref = base->active[mode][typing][s];
                bool active_ok = within(active, ref, .50, .05);
                bool colors_ok, cadence_ok = true;
                printf("  %4u %-6s %-5s %8.2f -> %6.2f %8u -> %-5u   ",
                       effects[mode], typing ? "typing" : "idle", side_name[s], ref, active, b->frames, c->frames);
                if (effects[mode] <= 1) {
                    colors_ok = memcmp(c->value, b->value, LED_BYTES) == 0;
                    printf("latched state %s", colors_ok ? "same" : "DIFFERENT");
                } else {
                    unsigned equal = 0, captured = c->samples < b->samples ? c->samples : b->samples;
                    for (unsigned i = 0; i < captured; ++i)
                        equal += memcmp(c->phase[i], b->phase[i], LED_BYTES) == 0;
                    colors_ok = equal == LED_SAMPLES;
                    cadence_ok = b->frames <= c->frames + fmax(2 * CPU_SECONDS, .05 * b->frames);
                    printf("%u/%u same phases", equal, LED_SAMPLES);
                }
                bool row_ok = active_ok && colors_ok && cadence_ok;
                printf("%s%s%s\n", active_ok ? "" : " (CPU regression)", cadence_ok ? "" : " (frame-rate regression)",
                       row_ok ? "" : " FAIL");
                ok &= row_ok;
            }
    return ok;
}

#include "link_faults.inc"
#include "key_order.inc"

int main(int argc, char **argv)
{
    if (argc != 3 && argc != 4 && argc != 5) fail("internal usage: iris-sim BUILD_DIR CANDIDATE [BASE | --faults LEGACY | --cpu MASTER | --order MASTER | --recovery MASTER]");
    setvbuf(stdout, NULL, _IOLBF, 0);
    puts("simavr: EIFR write-one-to-clear modeled; CPU excludes hardware vector entry (4 cycles per IRQ).");
    static Firmware candidate, base;
    static Results candidate_results, base_results;
    load_firmware(&candidate, argv[2], argv[1]);
    printf("Candidate: %s\n", argv[2]);
    if (argc == 5) {
        if (!strcmp(argv[3], "--order")) return !run_order(&candidate, !strcmp(argv[4], "right") ? RIGHT : LEFT, true);
        if (!strcmp(argv[3], "--recovery")) return !order_recovery_checks(&candidate, !strcmp(argv[4], "right") ? RIGHT : LEFT);
        if (!strcmp(argv[3], "--faults")) {
            load_firmware(&base, argv[4], argv[1]);
            return !run_faults(&candidate, &base);
        }
        if (!strcmp(argv[3], "--cpu")) {
            unsigned master = !strcmp(argv[4], "right") ? RIGHT : LEFT;
            bool passed = true;
            for (unsigned mode = 0; mode < EFFECTS; ++mode)
                for (unsigned typing = 0; typing < 2; ++typing)
                    passed &= cpu_check_master(&candidate, mode, typing, &candidate_results, master);
            return !passed;
        }
        fail("unknown test mode: %s", argv[3]);
    }
    bool ok = run_checks(&candidate, &candidate_results);
    for (unsigned master = 0; master < SIDES; ++master) ok &= run_order(&candidate, master, false);
    if (argc == 4) {
        bool identical = !strcmp(argv[2], argv[3]);
        if (!identical) {
            load_firmware(&base, argv[3], argv[1]);
            identical = !memcmp(&candidate, &base, sizeof(candidate));
        }
        if (identical) {
            printf("Base: %s (identical image and symbols)\n", argv[3]);
            ok &= compare(&candidate_results, &candidate_results, candidate.order_cooked != 0);
        } else {
            printf("Base: %s\n", argv[3]);
            ok &= run_checks(&base, &base_results);
            for (unsigned master = 0; master < SIDES; ++master) ok &= run_order(&base, master, false);
            ok &= compare(&candidate_results, &base_results, candidate.order_cooked != 0);
        }
    }
    printf("\nIris Rev7 regression: %s\n", ok ? "PASS" : "FAIL");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
