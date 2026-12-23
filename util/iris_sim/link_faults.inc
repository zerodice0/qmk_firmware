// SPDX-License-Identifier: GPL-2.0-or-later
#include <limits.h>
#include "avr_usb.h"

static void dual_contact(Bench *b, unsigned side, bool down, uint64_t at) {
    b->dual->contact_at[side][down ? DOWN : UP] = at;
    contact(b, input_key[side], down, at);
}

static bool dual_result(const Bench *b, unsigned left, unsigned right, const char *label) {
    const DualInput *w = b->dual;
    const unsigned expected[] = {left, right};
    bool ok = !w->other;
    for (unsigned s = 0; s < SIDES; ++s)
        for (unsigned k = 0; k < TARGETS; ++k)
            ok &= !w->last[s][k] && w->edges[s][k][DOWN] == expected[s] && w->edges[s][k][UP] == expected[s];
    printf("  %s %s master %-23s HID %u/%u + %u/%u, max press %.2f/%.2f ms, unexpected=%u\n",
           ok ? "PASS" : "FAIL", side_name[b->master], label,
           w->edges[LEFT][REPORT][DOWN], w->edges[LEFT][REPORT][UP],
           w->edges[RIGHT][REPORT][DOWN], w->edges[RIGHT][REPORT][UP],
           w->max_delay[LEFT][REPORT][DOWN] / (double)MS, w->max_delay[RIGHT][REPORT][DOWN] / (double)MS, w->other);
    return ok;
}

static void overlap_taps(Bench *b, uint64_t at, uint64_t duration, uint64_t offset, unsigned first) {
    dual_contact(b, first, true, at);
    run_to(b, at + offset, NULL, NULL);
    dual_contact(b, first ^ 1, true, at + offset);
    run_to(b, at + duration, NULL, NULL);
    dual_contact(b, first, false, at + duration);
    run_to(b, at + duration + offset, NULL, NULL);
    dual_contact(b, first ^ 1, false, at + duration + offset);
}

static bool voltage_check(const Bench *b) {
    printf("    active/passive rises=%u/%u, opposing drive cycles max=%" PRIu64 " total=%" PRIu64 "\n",
           b->active_rises, b->passive_rises, b->contention_max, b->contention_total);
    // Two CPU cycles for PORT-before-DDR, rounded up for the slower clock.
    return !b->contending && b->contention_max <= 3 && b->active_rises && b->passive_rises;
}

static bool alert_fault(Firmware *fw, unsigned master, unsigned drops, bool collision, unsigned rise_us) {
    Bench b;
    init(&b, fw, master, false);
    b.fault_wire = true;
    b.wire_rise_delay = rise_us * US;
    run_to(&b, BOOT, NULL, NULL);
    DualInput watch = {0};
    b.dual = &watch;
    b.drop_notifications = drops;
    b.force_collision = collision;
    uint64_t now = BOOT;
    // Complete two taps before the 80 ms fallback can service all of them.
    overlap_taps(&b, now, 5 * MS, 1 * MS, master ^ 1);
    run_to(&b, now + 21 * MS, NULL, NULL);
    overlap_taps(&b, now + 21 * MS, 11 * MS, 2 * MS, master);
    run_to(&b, now + 170 * MS, NULL, NULL);
    bool ok = dual_result(&b, 2, 2, collision ? "alert-request collision" : drops == UINT_MAX ? "all alerts suppressed" : "one alert suppressed");
    ok &= drops == UINT_MAX ? b.dropped_notifications >= 2 : b.dropped_notifications == drops;
    ok &= !collision || b.overlap == 1;
    ok &= voltage_check(&b) && resets_expected(&b, 0);
    printf("    rise=%u us, suppressed=%u, forced overlap=%u\n", rise_us, b.dropped_notifications, b.overlap);
    destroy(&b);
    return ok;
}

static bool stress(Firmware *fw, unsigned master, int left_skew, int right_skew, unsigned rise_us, unsigned rounds, const char *label) {
    Bench b;
    init(&b, fw, master, false);
    b.fault_wire = true;
    b.board[LEFT].rate = 1000 + left_skew;
    b.board[RIGHT].rate = 1000 + right_skew;
    b.wire_rise_delay = rise_us * US;
    run_to(&b, BOOT, NULL, NULL);
    DualInput watch = {0};
    b.dual = &watch;
    uint64_t now = BOOT;
    for (unsigned i = 0; i < rounds; ++i) {
        const uint64_t duration = random_range(&b.rng, 5 * MS, 20 * MS);
        const uint64_t offset = random_range(&b.rng, 0, 3 * MS);
        overlap_taps(&b, now, duration, offset, i & 1);
        now += duration + offset + random_range(&b.rng, 12 * MS, 17 * MS);
        run_to(&b, now, NULL, NULL);
    }
    bool ok = dual_result(&b, rounds, rounds, label);
    const uint8_t mode = (7 << 2) | 1;
    for (unsigned s = 0; s < SIDES; ++s) ok &= b.board[s].avr->data[fw->rgb] == mode;
    ok &= voltage_check(&b) && resets_expected(&b, 0) && b.ws_collisions;
    printf("    request starts=%u, start inside slave WS2812 flush=%u\n", b.master_starts, b.ws_collisions);
    destroy(&b);
    return ok;
}

static bool frame_loss_check(Firmware *fw, unsigned master, unsigned percent) {
    Bench b;
    init(&b, fw, master, false);
    b.fault_wire = true;
    b.wire_rise_delay = 6 * US;
    run_to(&b, BOOT, NULL, NULL);
    b.frame_loss = percent;
    b.master_starts = 0;
    DualInput watch = {0};
    b.dual = &watch;
    const unsigned remote = master ^ 1;
    uint64_t now = BOOT;
    dual_contact(&b, remote, true, now);
    run_to(&b, now += 30 * MS, NULL, NULL);
    for (unsigned i = 0; i < 40; ++i) {
        dual_contact(&b, master, true, now);
        run_to(&b, now += 6 * MS, NULL, NULL);
        dual_contact(&b, master, false, now);
        run_to(&b, now += 15 * MS, NULL, NULL);
    }
    dual_contact(&b, remote, false, now);
    run_to(&b, now += 130 * MS, NULL, NULL);
    char label[64];
    snprintf(label, sizeof(label), "%u%% reply loss, held key", percent);
    bool ok = dual_result(&b, master == LEFT ? 40 : 1, master == RIGHT ? 40 : 1, label);
    watch = (DualInput){0};
    for (unsigned i = 0; i < 160; ++i) {
        const uint64_t duration = random_range(&b.rng, 5 * MS, 20 * MS);
        const uint64_t offset = random_range(&b.rng, 0, 3 * MS);
        overlap_taps(&b, now, duration, offset, i & 1);
        now += duration + offset + random_range(&b.rng, 12 * MS, 18 * MS);
        run_to(&b, now, NULL, NULL);
    }
    run_to(&b, now + 130 * MS, NULL, NULL);
    snprintf(label, sizeof(label), "%u%% reply loss, rapid taps", percent);
    ok &= dual_result(&b, 160, 160, label);
    ok &= b.dropped_replies && b.dropped_replies < b.master_starts && voltage_check(&b) && resets_expected(&b, 0);
    printf("    suppressed replies on %u/%u requests\n", b.dropped_replies, b.master_starts);
    destroy(&b);
    return ok;
}

static bool low_noise_and_reconnect(Firmware *fw, unsigned master) {
    Bench b;
    init(&b, fw, master, false);
    b.fault_wire = true;
    b.wire_rise_delay = 6 * US;
    run_to(&b, BOOT, NULL, NULL);
    const unsigned remote = master ^ 1;
    uint64_t now = BOOT;
    Trial held = start_trial(&b, now, remote, true, false);
    run_to(&b, now += 20 * MS, &held, NULL);
    bool ok = check_trial(&b, &held, "before stuck PD0");
    Trial released = start_trial(&b, now, remote, false, false);
    released.next = NEVER;
    b.wire_hold_low = true;
    publish_wire(&b, now);
    run_to(&b, now += 110 * MS, &released, NULL);
    ok &= check_trial(&b, &released, "remote release while PD0 low");
    const unsigned before = b.master_starts;
    ok &= tap(&b, master, now, "local input while PD0 low");
    now += 72 * MS;
    ok &= b.master_starts == before;

    b.wire_hold_low = false;
    publish_wire(&b, now);
    Trial restored = start_trial(&b, now, remote, true, false);
    restored.next = NEVER;
    run_to(&b, now += 100 * MS, &restored, NULL);
    ok &= check_trial(&b, &restored, "remote restore after PD0 low");
    Trial up = start_trial(&b, now, remote, false, false);
    run_to(&b, now += 30 * MS, &up, NULL);
    ok &= check_trial(&b, &up, "remote release after PD0 low");

    DualInput watch = {0};
    b.dual = &watch;
    contact(&b, input_key[master], false, now);
    for (unsigned i = 0; i < 100; ++i) {
        b.wire_hold_low = true;
        publish_wire(&b, now);
        run_to(&b, now += (1 + i % 10) * US, NULL, NULL);
        b.wire_hold_low = false;
        publish_wire(&b, now);
        run_to(&b, now += 430 * US, NULL, NULL);
    }
    run_to(&b, now += 150 * MS, NULL, NULL);
    ok &= dual_result(&b, 0, 0, "PD0 noise (1–10 us)");

    // Old input queued off-cable must not be delivered on reconnect.
    b.cut = true;
    publish_wire(&b, now);
    for (unsigned i = 0; i < 20; ++i) {
        dual_contact(&b, remote, true, now);
        run_to(&b, now += 7 * MS, NULL, NULL);
        dual_contact(&b, remote, false, now);
        run_to(&b, now += 10 * MS, NULL, NULL);
    }
    b.cut = false;
    publish_wire(&b, now);
    run_to(&b, now += 150 * MS, NULL, NULL);
    ok &= dual_result(&b, 0, 0, "no stale replay");
    b.dual = NULL;
    ok &= tap(&b, remote, now, "remote input after reconnect");
    ok &= resets_expected(&b, 0) && voltage_check(&b);
    ok &= released.first[REPORT] < 62 * MS;
    printf("  %s %s master stuck-low release/recovery %.2f/%.2f ms\n", ok ? "PASS" : "FAIL", side_name[master],
           released.first[REPORT] / (double)MS, restored.first[REPORT] / (double)MS);
    destroy(&b);
    return ok;
}

static void reboot_half(Bench *b, unsigned side) {
    Board *board = &b->board[side];
    const uint64_t cycle = board->avr->cycle;
    avr_reset(board->avr);
    board->avr->cycle = cycle;
    board->sleeping = false;
    board->wake_at = 0;
    board->wire_pending = true;
    board->wire_new = WIRE_FLOAT;
    board->wire_data = false;
    board->low = 0;
    set_inputs(b, board);
}

static bool reconnect_static_rgb(Firmware *fw, unsigned master) {
    Bench b;
    init(&b, fw, master, false);
    uint8_t *host = b.board[master].avr->data + fw->rgb;
    uint8_t *peer = b.board[master ^ 1].avr->data + fw->rgb;
    uint64_t now = BOOT;
    run_to(&b, now, NULL, NULL);
    *host = (1 << 2) | 1;
    run_to(&b, now += 100 * MS, NULL, NULL);
    bool ok = *peer == *host;
    b.cut = true;
    publish_wire(&b, now);
    reboot_half(&b, master ^ 1);
    run_to(&b, now += 200 * MS, NULL, NULL);
    ok &= *peer != *host;
    b.cut = false;
    publish_wire(&b, now);
    const uint64_t start = now;
    while (now < start + 100 * MS && *peer != *host) run_to(&b, now += 100 * US, NULL, NULL);
    ok &= *peer == *host;
    printf("  %s %s master static RGB restored after reconnect in %.2f ms\n",
           ok ? "PASS" : "FAIL", side_name[master], (now - start) / (double)MS);
    destroy(&b);
    return ok;
}

static bool startup_and_reset(Firmware *fw, unsigned master, unsigned late) {
    Bench b;
    init(&b, fw, master, false);
    b.board[late].avr->cycle = 177 * MS;
    uint64_t now = 1100 * MS;
    run_to(&b, now, NULL, NULL);
    const unsigned remote = master ^ 1;
    bool ok = check_roles(&b) && tap(&b, remote, now, "startup skew");
    now += 72 * MS;
    reboot_half(&b, remote);
    ok &= tap(&b, master, now, "master input during slave reboot");
    now += 720 * MS;
    run_to(&b, now, NULL, NULL);
    ok &= check_roles(&b) && tap(&b, remote, now, "remote input after slave reboot");
    ok &= resets_expected(&b, 0);
    printf("  %s %s master %s powers on 177 ms late, slave-only reset\n", ok ? "PASS" : "FAIL", side_name[master], side_name[late]);
    destroy(&b);
    return ok;
}

static bool long_idle(Firmware *fw, unsigned master) {
    Bench b;
    init(&b, fw, master, false);
    run_to(&b, BOOT, NULL, NULL);
    b.board[master].avr->data[fw->rgb] &= ~3u;
    uint64_t now = 3800 * MS;
    run_to(&b, now, NULL, NULL);
    DualInput watch = {0};
    b.dual = &watch;
    overlap_taps(&b, now, 5 * MS, 500 * US, master ^ 1);
    run_to(&b, now + 100 * MS, NULL, NULL);
    bool ok = dual_result(&b, 1, 1, "first keys after idle");
    ok &= watch.max_delay[master][REPORT][DOWN] < 4 * MS && watch.max_delay[master ^ 1][REPORT][DOWN] < 10 * MS;
    destroy(&b);
    return ok;
}

static bool mixed(Firmware *fw, Firmware *legacy, unsigned master, bool new_master) {
    Bench b;
    init(&b, new_master ? fw : legacy, master, false);
    Firmware *other = new_master ? legacy : fw;
    avr_loadcode(b.board[master ^ 1].avr, other->image, (uint32_t)other->size, 0);
    run_to(&b, BOOT, NULL, NULL);
    bool ok = tap(&b, master, BOOT, "local key with mixed firmware");
    printf("  %s %s master mixed (%s on USB)\n", ok ? "PASS" : "FAIL", side_name[master], new_master ? "new" : "legacy");
    destroy(&b);
    return ok;
}

static bool timer_wrap(Firmware *fw, unsigned master) {
    Bench b;
    init(&b, fw, master, false);
    run_to(&b, BOOT, NULL, NULL);
    uint8_t *clock = b.board[master].avr->data + fw->clock;
    bool ok = true;
    const uint32_t inputs[] = {0xfd, 0xfffd, 0xfffffd, 0xfffffffd};
    for (unsigned i = 0; i < sizeof(inputs) / sizeof(*inputs); ++i) {
        for (unsigned j = 0; j < 4; ++j) clock[j] = inputs[i] >> (8 * j);
        run_to(&b, BOOT + (i + 1) * 9 * MS, NULL, NULL);
        uint32_t observed = (uint32_t)clock[0] | (uint32_t)clock[1] << 8 | (uint32_t)clock[2] << 16 | (uint32_t)clock[3] << 24;
        const uint32_t delta = observed - inputs[i];
        ok &= delta == 8 || delta == 9;
    }
    printf("  %s %s master 8/16/24/32-bit timer carries\n", ok ? "PASS" : "FAIL", side_name[master]);
    destroy(&b);
    return ok;
}

enum { USB_CONFIGURED = 4, USB_SUSPENDED = 5, UD_CON = 0xe0, UD_INT = 0xe1 };

static bool usb_transfer(avr_t *avr, uint32_t code, uint8_t *data, unsigned size) {
    struct avr_io_usb pkt = {.pipe = 0, .sz = size, .buf = data};
    const int ret = avr_ioctl(avr, code, &pkt);
    if (ret) printf("    USB operation %08" PRIx32 " returned %d\n", code, ret);
    return ret == AVR_IOCTL_USB_OK;
}

static void usb_gen(Bench *b, unsigned bit) {
    avr_t *avr = b->board[b->master].avr;
    // The model has no suspend/resume host ioctl. Hardware clears SUSPI
    // on resume; reproduce the flags before asking the model to raise USB_GEN.
    if (bit == 4) avr->data[UD_INT] &= ~1u;
    avr->data[UD_INT] |= 1u << bit;
    avr_ioctl(avr, AVR_IOCTL_USB_VBUS, avr);
}

static bool usb_wait(Bench *b, uint64_t *now, unsigned address, uint8_t expected, uint64_t timeout) {
    const uint8_t *ram = master_data(b);
    const uint64_t stop = *now + timeout;
    do {
        if (ram[address] == expected) return true;
        run_to(b, *now += US, NULL, NULL);
    } while (*now < stop);
    return ram[address] == expected;
}

static void usb_drain_inputs(avr_t *avr)
{
    for (unsigned ep = 1; ep <= 4; ++ep) {
        uint8_t data[64];
        struct avr_io_usb report = {.pipe = ep, .sz = sizeof(data), .buf = data};
        avr_ioctl(avr, AVR_IOCTL_USB_READ, &report);
    }
}

static bool usb_configure(Bench *b, uint64_t *now)
{
    avr_t *avr = b->board[b->master].avr;
    run_to(b, *now = BOOT, NULL, NULL);
    avr->data[b->fw->rgb] &= ~3u;
    bool ok = !avr_ioctl(avr, AVR_IOCTL_USB_RESET, NULL);
    uint8_t cfg[] = {0, 9, 1, 0, 0, 0, 0, 0}; // SET_CONFIGURATION
    run_to(b, *now += 10 * MS, NULL, NULL);
    ok &= usb_transfer(avr, AVR_IOCTL_USB_SETUP, cfg, sizeof(cfg));
    run_to(b, *now += 10 * MS, NULL, NULL);
    ok &= usb_transfer(avr, AVR_IOCTL_USB_READ, NULL, 0);
    usb_gen(b, 4); // Arm SUSPI as hardware does after the initial resume.
    run_to(b, *now += 501 * MS, NULL, NULL);
    const unsigned state = b->fw->usb_idle_state ? b->fw->usb_idle_state : b->fw->usb_state;
    return ok && avr->data[state] == USB_CONFIGURED;
}

static bool usb_enable_wakeup(Bench *b, uint64_t *now)
{
    avr_t *avr = b->board[b->master].avr;
    uint8_t feature[] = {0, 3, 1, 0, 0, 0, 0, 0}; // SET_FEATURE (DEVICE_REMOTE_WAKEUP)
    bool ok = usb_transfer(avr, AVR_IOCTL_USB_SETUP, feature, sizeof(feature));
    run_to(b, *now += 10 * MS, NULL, NULL);
    return usb_transfer(avr, AVR_IOCTL_USB_READ, NULL, 0) && ok;
}

static bool usb_idle_check(Firmware *fw, unsigned master, bool lost_alert) {
    Bench b;
    init(&b, fw, master, false);
    b.fault_wire = true;
    b.wire_rise_delay = 6 * US;
    Board *board = &b.board[master];
    avr_t *avr = board->avr;
    board->gate_timer0 = true;
    if (!fw->usb_state || !fw->watchdog_vector || !fw->led_status) fail("USB or WDT symbols missing");
    const unsigned idle_state = fw->usb_idle_state ? fw->usb_idle_state : fw->usb_state;
    uint64_t now;
    bool ok = usb_configure(&b, &now);

    uint64_t led_max = 0;
    for (uint8_t led = 1; led <= 4 && ok; ++led) {
        uint8_t rpt[] = {0x21, 9, 0, 2, 0, 0, 1, 0}; // HID SET_REPORT (keyboard LEDs)
        ok &= usb_transfer(avr, AVR_IOCTL_USB_SETUP, rpt, sizeof(rpt));
        run_to(&b, now += 250 * US, NULL, NULL);
        ok &= usb_transfer(avr, AVR_IOCTL_USB_WRITE, &led, 1);
        const uint64_t start = now;
        ok &= usb_wait(&b, &now, fw->led_status, led, 1004 * US);
        if (now - start > led_max) led_max = now - start;
        ok &= usb_transfer(avr, AVR_IOCTL_USB_READ, NULL, 0);
        run_to(&b, now += 23317 * US, NULL, NULL);
    }

    ok &= usb_enable_wakeup(&b, &now);
    usb_gen(&b, 0);
    const uint64_t suspend_start = now;
    ok &= usb_wait(&b, &now, idle_state, USB_SUSPENDED, 1004 * US);
    const uint64_t suspend_latency = now - suspend_start;

    // simavr leaves Timer0 running in Power-down, so a tick can already be
    // pending at each wake. Count delivered ticks instead of allowing slack.
    b.measure_start = now;
    b.measure_end = now + 37 * MS;
    const unsigned ticks_before = board->tick_entries;
    const unsigned count_before = board->wdt_entries;
    const uint16_t clock_before = avr->data[fw->clock] | (uint16_t)avr->data[fw->clock + 1] << 8;
    run_to(&b, now += 37 * MS, NULL, NULL);
    const uint16_t clock_after = avr->data[fw->clock] | (uint16_t)avr->data[fw->clock + 1] << 8;
    const unsigned compensation = board->wdt_entries - count_before;
    const uint16_t elapsed = clock_after - clock_before;
    ok &= compensation >= 2 && elapsed == compensation * 17 + (board->tick_entries - ticks_before);

    if (lost_alert) b.drop_notifications = UINT_MAX;
    const Key remote = input_key[master ^ 1];
    const uint64_t press = now;
    contact(&b, remote, true, now);
    uint64_t wake = NEVER;
    while (now < press + 110 * MS && wake == NEVER) {
        run_to(&b, now += 20 * US, NULL, NULL);
        if (now == press + 5 * MS) contact(&b, remote, false, now);
        if (avr->data[UD_CON] & 2) wake = now; // RMWKUP request became visible.
    }
    ok &= wake != NEVER && (!lost_alert || (wake > press + 5 * MS && b.dropped_notifications));
    contact(&b, remote, false, now);
    avr->data[UD_CON] &= ~2u; // Model completion of the hardware resume signal.
    usb_gen(&b, 4);
    const uint64_t resume_start = now;
    uint64_t resume_latency = NEVER;
    while (now < resume_start + 25 * MS && avr->data[idle_state] != USB_CONFIGURED) {
        usb_drain_inputs(avr);
        run_to(&b, now += 8 * US, NULL, NULL);
        if (resume_latency == NEVER && avr->data[fw->usb_state] == USB_CONFIGURED) resume_latency = now - resume_start;
    }
    ok &= resume_latency <= 1004 * US && avr->data[idle_state] == USB_CONFIGURED;
    if (!ok) printf("    USB state=%u scheduler=%u UDINT=%02x UDIEN=%02x PC=%04x\n",
                    avr->data[fw->usb_state], avr->data[idle_state], avr->data[UD_INT], avr->data[UD_INT + 1], avr->pc);
    printf("  %s %s master USB %s: LED %.0f us, suspend %.0f us, WDT %u (%u ticks), remote wake %.2f ms, resume %.0f us (main loop %.0f us)\n",
           ok ? "PASS" : "FAIL", side_name[master], lost_alert ? "all alerts dropped" : "alert delivered",
           led_max / (double)US, suspend_latency / (double)US, compensation, elapsed,
           wake == NEVER ? -1.0 : (wake - press) / (double)MS,
           resume_latency == NEVER ? -1.0 : resume_latency / (double)US, (now - resume_start) / (double)US);
    destroy(&b);
    return ok;
}

static bool order_reconnect(Firmware *fw, unsigned master)
{
    Bench b;
    init(&b, fw, master, false);
    const unsigned peer = master ^ 1;
    const Key held = input_key[peer], new_key = {peer, held.row, held.col == 1 ? 2 : 4};
    uint64_t now = BOOT;
    run_to(&b, now, NULL, NULL);
    contact(&b, held, true, now);
    run_to(&b, now += 100 * MS, NULL, NULL);
    bool ok = has_matrix(&b, held) && report_count(&b, peer) == 1;
    printf("  %s USB repeated 300 ms cut (restored old/new):", side_name[master]);
    for (unsigned i = 0; i < 3; ++i) {
        b.cut = true;
        publish_wire(&b, now);
        run_to(&b, now += 150 * MS, NULL, NULL);
        ok &= !has_matrix(&b, held) && !report_count(&b, peer);
        if (i == 2) contact(&b, new_key, true, now);
        run_to(&b, now += 150 * MS, NULL, NULL);
        ok &= !has_matrix(&b, new_key);
        b.cut = false;
        publish_wire(&b, now);
        run_to(&b, now += 400 * MS, NULL, NULL);
        const bool old = has_matrix(&b, held) && report_count(&b, peer) == 1;
        const bool added = has_matrix(&b, new_key);
        printf(" %u/%u", old, added);
        ok &= old && added == (i == 2);
    }
    destroy(&b);
    printf(" %s\n", ok ? "PASS" : "FAIL");
    return ok;
}

static bool order_drop_cached_row(Firmware *fw, unsigned master)
{
    Bench b;
    init(&b, fw, master, false);
    uint64_t now = BOOT;
    run_to(&b, now, NULL, NULL);
    const Key key = input_key[master ^ 1];
    contact(&b, key, true, now);
    run_to(&b, now += 60 * MS, NULL, NULL);
    bool ok = has_matrix(&b, key) && report_count(&b, key.side) == 1;
    uint8_t *mem = b.board[master].avr->data;
    const unsigned shared = mem[fw->shmem] | (unsigned)mem[fw->shmem + 1] << 8;
    if (!fw->shmem || shared < 0x100 || shared > b.board[master].avr->ramend - ROWS - 3)
        fail("cannot locate the split matrix cache");
    // Inject the effect of bad data after integrity and sequence checks.
    const unsigned mask = 1u << key.col;
    mem[shared + (fw->order_cooked ? 3 : 1) + key.row] &= ~mask;
    mem[fw->matrix + key.side * ROWS + key.row] &= ~mask;
    const uint64_t start = now;
    while (!has_matrix(&b, key) && now - start < 1120 * MS)
        run_to(&b, now += 200 * US, NULL, NULL);
    ok &= has_matrix(&b, key);
    printf("  %s %s USB same-sequence row repair %.2f ms (held unchanged)\n",
           ok ? "PASS" : "FAIL", side_name[master], (now - start) / (double)MS);
    destroy(&b);
    return ok;
}

static uint16_t order_link_clock(const Bench *b)
{
    const unsigned address = b->fw->order_link_at;
    return master_data(b)[address] | (uint16_t)master_data(b)[address + 1] << 8;
}

static bool order_usb_chord(Firmware *fw, unsigned master)
{
    Bench b;
    init(&b, fw, master, false);
    b.fault_wire = true;
    b.wire_rise_delay = 6 * US;
    Board *board = &b.board[master];
    avr_t *avr = board->avr;
    board->gate_timer0 = true;
    const unsigned idle_state = fw->usb_idle_state ? fw->usb_idle_state : fw->usb_state;
    uint64_t now;
    bool ok = usb_configure(&b, &now);
    ok &= usb_enable_wakeup(&b, &now);
    usb_gen(&b, 0);
    ok &= usb_wait(&b, &now, idle_state, USB_SUSPENDED, 2 * MS);
    run_to(&b, now += 37 * MS, NULL, NULL);

    const Key first = input_key[master], second = {master, first.row, first.col == 1 ? 2 : 4};
    contact(&b, first, true, now);
    contact(&b, second, true, now);
    const uint64_t limit = now + 110 * MS;
    while (!(avr->data[UD_CON] & 2) && now < limit) run_to(&b, now += 20 * US, NULL, NULL);
    const bool both = has_matrix(&b, first) && has_matrix(&b, second);
    ok &= (avr->data[UD_CON] & 2) && both;
    run_to(&b, now += 5 * MS, NULL, NULL);
    const uint16_t suspended_link = order_link_clock(&b);
    avr->data[UD_CON] &= ~2u;
    usb_gen(&b, 4);

    uint8_t leaked = 0;
    for (const uint64_t end = now + 30 * MS; now < end;) {
        usb_drain_inputs(avr);
        run_to(&b, now += 8 * US, NULL, NULL);
        for (unsigned i = 2; i < REPORT_SIZE; ++i) leaked |= master_data(&b)[fw->report + i];
    }
    const bool wake_ok = ok && !leaked && avr->data[idle_state] == USB_CONFIGURED;
    printf("  %s %s USB two-key wake: both present before resume=%u, leaked HID=%02x\n",
           wake_ok ? "PASS" : "FAIL", side_name[master], both, leaked);

    contact(&b, first, false, now);
    contact(&b, second, false, now);
    for (const uint64_t end = now + 12 * MS; now < end;) {
        usb_drain_inputs(avr);
        run_to(&b, now += 20 * US, NULL, NULL);
    }
    contact(&b, first, true, now);
    bool local_hid = false;
    for (const uint64_t end = now + 10 * MS; now < end;) {
        usb_drain_inputs(avr);
        run_to(&b, now += 20 * US, NULL, NULL);
        local_hid |= report_count(&b, master) != 0;
    }
    contact(&b, first, false, now);
    for (const uint64_t end = now + 9 * MS; now < end;) {
        usb_drain_inputs(avr);
        run_to(&b, now += 20 * US, NULL, NULL);
    }
    const bool resampled = order_link_clock(&b) != suspended_link;
    const Key peer = input_key[master ^ 1];
    contact(&b, peer, true, now);
    const uint64_t press = now + 1250 * US;
    bool received_first = false, got_local = false;
    while (now < press + 15 * MS && !got_local) {
        if (now == press) contact(&b, first, true, now);
        usb_drain_inputs(avr);
        const uint64_t next = now + 20 * US;
        run_to(&b, now = now < press && next > press ? press : next, NULL, NULL);
        got_local = report_count(&b, master) != 0;
        if (got_local) received_first = report_count(&b, peer.side) != 0;
    }
    const bool resumed = avr->data[idle_state] == USB_CONFIGURED && local_hid &&
                         (!fw->order_cooked || resampled) && got_local && received_first;
    printf("  %s %s USB post-resume local-only input: local HID=%u, matrix exchange=%u, next peer press first=%u\n",
           resumed ? "PASS" : "FAIL", side_name[master], local_hid, resampled, received_first);
    destroy(&b);
    return wake_ok && resumed;
}

static bool order_recovery_checks(Firmware *fw, unsigned master)
{
    bool ok = order_reconnect(fw, master);
    ok &= order_usb_chord(fw, master);
    ok &= order_drop_cached_row(fw, master);
    return ok;
}

static bool run_faults(Firmware *fw, Firmware *legacy) {
    if (!fw->pulse_start) fail("candidate lacks the change-notification transport");
    bool ok = true;
    for (unsigned m = 0; m < SIDES; ++m) {
        static const unsigned rises[] = {2, 3, 4, 6};
        for (unsigned i = 0; i < sizeof(rises) / sizeof(*rises); ++i) {
            char label[48];
            snprintf(label, sizeof(label), "%u us rise + clock skew", rises[i]);
            ok &= alert_fault(fw, m, 1, false, rises[i]);
            ok &= alert_fault(fw, m, UINT_MAX, false, rises[i]);
            ok &= alert_fault(fw, m, 0, true, rises[i]);
            ok &= stress(fw, m, -10, +10, rises[i], 36, label);
        }
        ok &= low_noise_and_reconnect(fw, m);
        ok &= reconnect_static_rgb(fw, m);
        ok &= startup_and_reset(fw, m, m);
        ok &= startup_and_reset(fw, m, m ^ 1);
        ok &= long_idle(fw, m);
        ok &= mixed(fw, legacy, m, true);
        ok &= mixed(fw, legacy, m, false);
        ok &= timer_wrap(fw, m);
        ok &= stress(fw, m, -10, +10, 0, 36, "clock -1%/+1%");
        ok &= stress(fw, m, +10, -10, 0, 36, "clock +1%/-1%");
        ok &= stress(fw, m, 0, 0, 6, 1000, "2,000 rapid taps RGB 7");
        ok &= frame_loss_check(fw, m, 10);
        ok &= frame_loss_check(fw, m, 30);
        ok &= frame_loss_check(fw, m, 50);
        ok &= usb_idle_check(fw, m, false);
        ok &= usb_idle_check(fw, m, true);
        if (fw->order_cooked) ok &= order_recovery_checks(fw, m);
    }
    printf("Split faults: %s\n", ok ? "PASS" : "FAIL");
    return ok;
}
