// SPDX-License-Identifier: GPL-2.0-or-later

enum { ORDER_RAW, ORDER_COOKED, ORDER_MATRIX, ORDER_HID, ORDER_SENSORS };
enum { ORDER_TRIALS = 50, ORDER_PHASES = 5, ORDER_STEPS = 25, ORDER_STEP_US = 250 };

struct OrderTrial {
    Trial contact[SIDES];
    uint64_t first[SIDES][ORDER_SENSORS];
    uint64_t row_read[SIDES], scan_gap[SIDES], ws_start[SIDES], ws_max[SIDES];
    uint64_t render_start[SIDES], render_max[SIDES];
    unsigned render_sp[SIDES];
    bool last[SIDES][ORDER_SENSORS];
    bool row_selected[SIDES], shift, shifted;
    unsigned count[SIDES][ORDER_SENSORS];
};

static const Key shift_key[SIDES] = {{LEFT, 3, 0}, {RIGHT, 3, 0}};

static void observe_order(Bench *b, Board *board, uint64_t now)
{
    OrderTrial *o = b->order;
    const unsigned s = board->side;
    Trial *trial = &o->contact[s];
    if (now >= trial->next) advance_contact(b, trial, now);
    const Key k = trial->key;
    const unsigned mask = 1u << k.col;
    const uint8_t *ram = board->avr->data;
    const bool mst = s == b->master;
    const unsigned cooked = mst && b->fw->order_cooked ? b->fw->order_cooked : b->fw->matrix + s * ROWS;
    const uint8_t *report = ram + b->fw->report;
    const bool state[] = { (ram[b->fw->raw + k.row] & mask) != 0,
                           (ram[cooked + k.row] & mask) != 0,
                           mst && has_matrix(b, k), mst && report_count(b, s) != 0 };
    for (unsigned i = 0; i < (mst ? ORDER_SENSORS : ORDER_MATRIX); ++i) {
        if (state[i] == o->last[s][i]) continue;
        o->last[s][i] = state[i];
        ++o->count[s][i];
        if (state[i] == trial->down && o->first[s][i] == NEVER) o->first[s][i] = now;
    }
    if (mst) {
        const unsigned peer = s ^ 1;
        const bool remote_hid = o->shift ? (report[0] & (peer == LEFT ? 2 : 32)) != 0 : report_count(b, peer) != 0;
        for (unsigned i = ORDER_MATRIX; i <= ORDER_HID; ++i) {
            const bool value = i == ORDER_MATRIX ? has_matrix(b, o->contact[peer].key) : remote_hid;
            if (value == o->last[peer][i]) continue;
            o->last[peer][i] = value;
            ++o->count[peer][i];
            if (value == o->contact[peer].down && o->first[peer][i] == NEVER) o->first[peer][i] = now;
        }
        if (o->shift && o->first[s][ORDER_HID] == now) o->shifted = remote_hid;
    }
    const bool row_low = output_low(board, rows[s][k.row]);
    const bool adjacent_low = output_low(board, rows[s][(k.row + 1) % ROWS]);
    const bool selected = row_low && !adjacent_low;
    if (row_low && adjacent_low) o->row_read[s] = 0; // all rows driven: idle detection
    if (selected && !o->row_selected[s]) {
        if (o->row_read[s] && now - o->row_read[s] > o->scan_gap[s]) o->scan_gap[s] = now - o->row_read[s];
        o->row_read[s] = now;
    }
    o->row_selected[s] = selected;
    const unsigned pc = board->avr->pc;
    if (o->render_start[s]) {
        const unsigned sp = ram[0x5d] | (unsigned)ram[0x5e] << 8;
        if (sp > o->render_sp[s]) {
            if (now - o->render_start[s] > o->render_max[s]) o->render_max[s] = now - o->render_start[s];
            o->render_start[s] = 0;
        }
    } else if (pc == b->fw->rgb_task && ram[b->fw->rgb_state] == RGB_RENDERING) {
        o->render_sp[s] = ram[0x5d] | (unsigned)ram[0x5e] << 8;
        o->render_start[s] = now;
    }
    if (pc >= b->fw->ws_start && pc < b->fw->ws_end && b->fw->ws_start != 0) {
        if (!o->ws_start[s]) o->ws_start[s] = now;
    } else if (o->ws_start[s]) {
        if (now - o->ws_start[s] > o->ws_max[s]) o->ws_max[s] = now - o->ws_start[s];
        o->ws_start[s] = 0;
    }
}

static bool order_at_rest(const Bench *b, const Key keys[SIDES], const bool down[SIDES], bool shift)
{
    for (unsigned s = 0; s < SIDES; ++s) {
        const bool hid = shift && s != b->master ?
            (master_data(b)[b->fw->report] & (s == LEFT ? 2 : 32)) != 0 : report_count(b, s) != 0;
        if (has_matrix(b, keys[s]) == down[s] || hid == down[s]) return false;
    }
    return true;
}

static OrderTrial pair_trial(Bench *b, const Key keys[SIDES], const bool down[SIDES], uint64_t *now,
                             unsigned lead, unsigned gap, bool bounce, bool shift)
{
    for (unsigned s = 0; s < SIDES; ++s) contact(b, keys[s], !down[s], *now);
    uint64_t start = *now + 9 * MS + random_range(&b->rng, 0, 6 * MS);
    run_to(b, start, NULL, NULL);
    const uint64_t deadline = start + 80 * MS;
    while (!order_at_rest(b, keys, down, shift) && start < deadline) {
        start += 2 * MS;
        run_to(b, start, NULL, NULL);
    }
    if (!order_at_rest(b, keys, down, shift)) fail("paired trial did not reach its initial matrix and HID states");
    OrderTrial o = { .shift = shift };
    for (unsigned s = 0; s < SIDES; ++s) {
        o.contact[s] = start_trial(b, start + (s != lead ? gap : 0), s, down[s], bounce);
        o.contact[s].key = keys[s];
        for (unsigned i = 0; i < ORDER_SENSORS; ++i) {
            o.first[s][i] = NEVER;
            o.last[s][i] = !down[s];
        }
    }
    *now = start + gap + (bounce ? 15 : 12) * MS;
    b->order = &o;
    run_to(b, *now, NULL, NULL);
    b->order = NULL;
    return o;
}

static void order_rgb(Bench *b, unsigned effect)
{
    run_to(b, BOOT, NULL, NULL);
    uint8_t *config = b->board[b->master].avr->data + b->fw->rgb;
    // The normal task sees this config transition; use the off key path for zero.
    if (effect) {
        *config = (effect << 2) | 1u;
    } else {
        const Key layer = {LEFT, 4, 5}, toggle = {LEFT, 0, 4};
        contact(b, layer, true, BOOT);
        run_to(b, BOOT + 30 * MS, NULL, NULL);
        contact(b, toggle, true, BOOT + 30 * MS);
        run_to(b, BOOT + 60 * MS, NULL, NULL);
        contact(b, toggle, false, BOOT + 60 * MS);
        contact(b, layer, false, BOOT + 60 * MS);
    }
    run_to(b, 1000 * MS, NULL, NULL);
    for (unsigned s = 0; s < SIDES; ++s) {
        const uint8_t actual = b->board[s].avr->data[b->fw->rgb];
        if (effect ? actual != ((effect << 2) | 1u) : actual & 3u)
            fail("%s order fixture could not set RGB %u (config %#x)", side_name[s], effect, actual);
    }
}

static bool order_solo_and_short_tap(Firmware *fw, unsigned master)
{
    Bench b;
    init(&b, fw, master, true);
    run_to(&b, BOOT, NULL, NULL);
    b.board[master].avr->data[fw->rgb] &= ~3u;
    uint64_t now = 1100 * MS;
    run_to(&b, now, NULL, NULL);
    Samples latency = {0};
    bool ok = true;
    for (unsigned i = 0; i < ORDER_TRIALS; ++i) {
        now += random_range(&b.rng, 0, 7 * MS);
        Trial press = start_trial(&b, now, master, true, false);
        run_to(&b, now += 13 * MS, &press, NULL);
        ok &= check_trial(&b, &press, "disconnected order press");
        if (press.first[REPORT] != NEVER) {
            latency.total += press.first[REPORT];
            if (press.first[REPORT] > latency.max) latency.max = press.first[REPORT];
            ++latency.count;
        }
        Trial release = start_trial(&b, now, master, false, false);
        run_to(&b, now += 20 * MS, &release, NULL);
        ok &= check_trial(&b, &release, "disconnected order release");
    }
    const Stats solo = stats(&latency);
    printf("order-solo,%s,%.3f/%.3f ms (%u samples)\n", side_name[master], solo.mean, solo.max, latency.count);
    destroy(&b);

    if (!fw->order_cooked) return ok;
    init(&b, fw, master, false);
    order_rgb(&b, 0);
    b.fault_wire = true;
    now = 1100 * MS;
    run_to(&b, now, NULL, NULL);
    b.frame_loss = 100;
    DualInput tap = {0};
    tap.contact_at[master][DOWN] = now;
    tap.contact_at[master][UP] = now + 1500 * US;
    b.dual = &tap;
    contact(&b, input_key[master], true, now);
    run_to(&b, now += 1500 * US, NULL, NULL);
    contact(&b, input_key[master], false, now);
    run_to(&b, now += 40 * MS, NULL, NULL);
    bool short_ok = b.dropped_replies && !tap.other;
    for (unsigned s = 0; s < SIDES; ++s)
        for (unsigned i = 0; i < TARGETS; ++i)
            for (unsigned e = 0; e < DIRECTIONS; ++e) short_ok &= tap.edges[s][i][e] == (s == master);
    printf("order-short-tap,%s,%s,%.3f/%.3f ms,%u dropped replies\n", side_name[master], short_ok ? "PASS" : "FAIL",
           tap.max_delay[master][REPORT][DOWN] / (double)MS, tap.max_delay[master][REPORT][UP] / (double)MS, b.dropped_replies);
    destroy(&b);
    return ok && short_ok;
}

static void order_phases(Bench fixture[], uint64_t now[], Firmware *fw, unsigned master, unsigned effect)
{
    for (unsigned p = 0; p < ORDER_PHASES; ++p) {
        init(&fixture[p], fw, master, false);
        fixture[p].board[master ^ 1].avr->cycle = p * 191 * US;
        fixture[p].rng ^= p;
        fixture[p].bounce_rng ^= p;
        order_rgb(&fixture[p], effect);
        now[p] = 1000 * MS;
    }
}

static bool run_order(Firmware *fw, unsigned master, bool sweep)
{
    static const char *const combo[] = {"down/down", "down/up", "up/down"};
    const char *only = sweep ? getenv("IRIS_SIM_ORDER_EFFECT") : NULL;
    unsigned select = EFFECTS;
    if (only) {
        for (unsigned i = 0; i < EFFECTS; ++i) {
            char name[8];
            snprintf(name, sizeof(name), "%u", effects[i]);
            if (!strcmp(only, name)) select = i;
        }
        if (select == EFFECTS) fail("IRIS_SIM_ORDER_EFFECT must be 0, 1, 7 or 12");
    }
    bool ok = true;
    printf("Key order %s USB (%s); raw,cooked,matrix,HID reversed/tied/missing/extra, matrix/HID reversed vs cooked\n",
           side_name[master], fw->order_cooked ? "enabled" : "informational");
    if (!only || select == 0) ok &= order_solo_and_short_tap(fw, master);
    Bench fixture[ORDER_PHASES];
    uint64_t now[ORDER_PHASES];
    for (unsigned mode = 0; mode < EFFECTS; ++mode) {
        if (only && mode != select) continue;
        order_phases(fixture, now, fw, master, effects[mode]);
        uint64_t scan[SIDES] = {0}, ws[SIDES] = {0}, render[SIDES] = {0};
        for (unsigned bounce = 0; bounce < 2; ++bounce)
            for (unsigned leading = 0; leading < SIDES; ++leading)
                for (unsigned c = 0; c < 3; ++c) {
                    const unsigned lead = master ^ leading, next = lead ^ 1;
                    bool down[SIDES];
                    down[lead] = c != 2;
                    down[next] = c != 1;
                    for (unsigned step = 0; step < ORDER_STEPS; ++step) {
                        if (!sweep && step != 2 && step != 5 && step != 24) continue;
                        unsigned reversed[ORDER_SENSORS] = {0}, tied[ORDER_SENSORS] = {0}, missing[ORDER_SENSORS] = {0};
                        unsigned extra[ORDER_SENSORS] = {0}, vs_cooked[2] = {0};
                        uint64_t latency[TARGETS] = {0}, max[TARGETS] = {0};
                        for (unsigned rep = 0; rep < ORDER_TRIALS; ++rep) {
                            unsigned p = rep % ORDER_PHASES;
                            OrderTrial pair = pair_trial(&fixture[p], input_key, down, &now[p], lead, step * ORDER_STEP_US * US, bounce, false);
                            for (unsigned s = 0; s < SIDES; ++s) {
                                if (pair.scan_gap[s] > scan[s]) scan[s] = pair.scan_gap[s];
                                if (pair.ws_max[s] > ws[s]) ws[s] = pair.ws_max[s];
                                if (pair.render_max[s] > render[s]) render[s] = pair.render_max[s];
                            }
                            for (unsigned i = 0; i < ORDER_SENSORS; ++i) {
                                uint64_t a = pair.first[lead][i], z = pair.first[next][i];
                                if (a == NEVER || z == NEVER) {
                                    ++missing[i];
                                    continue;
                                }
                                reversed[i] += step && a > z;
                                tied[i] += a == z;
                                if (i != ORDER_RAW) extra[i] += pair.count[lead][i] != 1 || pair.count[next][i] != 1;
                                if (i < ORDER_MATRIX) continue;
                                unsigned k = i - ORDER_MATRIX;
                                if (pair.first[lead][ORDER_COOKED] != NEVER && pair.first[next][ORDER_COOKED] != NEVER) {
                                    uint64_t p = pair.first[lead][ORDER_COOKED], q = pair.first[next][ORDER_COOKED];
                                    vs_cooked[k] += (p < q && a >= z) || (p > q && a <= z);
                                }
                                if (pair.first[master][i] >= pair.contact[master].start) {
                                    uint64_t delay = pair.first[master][i] - pair.contact[master].start;
                                    latency[k] += delay;
                                    if (delay > max[k]) max[k] = delay;
                                }
                            }
                        }
                        printf("order,%s,%u,%u,%s,%s,%u,%u", side_name[master], effects[mode], bounce,
                               leading ? "slave" : "master", combo[c], step * ORDER_STEP_US, ORDER_TRIALS);
                        for (unsigned i = 0; i < ORDER_SENSORS; ++i) printf(",%u/%u/%u/%u", reversed[i], tied[i], missing[i], extra[i]);
                        printf(",%u,%u,%.3f/%.3f,%.3f/%.3f\n", vs_cooked[0], vs_cooked[1], latency[0] / (MS * (double)ORDER_TRIALS),
                               max[0] / (double)MS, latency[1] / (MS * (double)ORDER_TRIALS), max[1] / (double)MS);
                        if (fw->order_cooked) {
                            ok &= !missing[ORDER_MATRIX] && !missing[ORDER_HID] && !extra[ORDER_MATRIX] && !extra[ORDER_HID];
                            if (!bounce && c == 0 && effects[mode] <= 1 && step * ORDER_STEP_US >= 1250)
                                ok &= !reversed[ORDER_MATRIX] && !reversed[ORDER_HID] && !tied[ORDER_HID];
                        }
                    }
                }
        printf("order-stalls,%s,%u,scan=%.3f/%.3f,render=%.3f/%.3f,ws=%.3f/%.3f ms\n", side_name[master], effects[mode],
               scan[0] / (double)MS, scan[1] / (double)MS, render[0] / (double)MS, render[1] / (double)MS,
               ws[0] / (double)MS, ws[1] / (double)MS);
        for (unsigned p = 0; p < ORDER_PHASES; ++p) {
            ok &= resets_expected(&fixture[p], 0);
            destroy(&fixture[p]);
        }
    }
    if (only && select != 0) {
        printf("Key order %s USB RGB %u: %s\n", side_name[master], effects[select],
               fw->order_cooked ? (ok ? "PASS" : "FAIL") : "information only");
        return !fw->order_cooked || ok;
    }
    order_phases(fixture, now, fw, master, 0);
    Key keys[SIDES] = {input_key[LEFT], input_key[RIGHT]};
    keys[master ^ 1] = shift_key[master ^ 1];
    const bool down[SIDES] = {true, true};
    for (unsigned step = 1; step < ORDER_STEPS; ++step) {
        if (!sweep && step != 2 && step != 5 && step != 24) continue;
        unsigned shifted = 0;
        for (unsigned rep = 0; rep < ORDER_TRIALS; ++rep) {
            unsigned p = rep % ORDER_PHASES;
            OrderTrial pair = pair_trial(&fixture[p], keys, down, &now[p], master ^ 1, step * ORDER_STEP_US * US, false, true);
            shifted += pair.shifted;
        }
        printf("order-shift,%s,%u,%u/%u\n", side_name[master], step * ORDER_STEP_US, shifted, ORDER_TRIALS);
        if (fw->order_cooked && step * ORDER_STEP_US >= 1250) ok &= shifted == ORDER_TRIALS;
    }
    bool released[SIDES] = {true, true};
    released[master ^ 1] = false;
    for (unsigned leading = 0; leading < SIDES; ++leading) {
        for (unsigned step = 2; step < ORDER_STEPS; step += 11) {
            unsigned shifted = 0, cooked_shifted = 0;
            for (unsigned rep = 0; rep < ORDER_TRIALS; ++rep) {
                unsigned p = rep % ORDER_PHASES;
                OrderTrial pair = pair_trial(&fixture[p], keys, released, &now[p], master ^ leading, step * ORDER_STEP_US * US, false, true);
                shifted += pair.shifted;
                cooked_shifted += pair.first[master][ORDER_COOKED] < pair.first[master ^ 1][ORDER_COOKED];
            }
            printf("order-shift-release,%s,%s,%u,HID=%u/%u,cooked=%u/%u\n",
                   side_name[master], leading ? "slave" : "master", step * ORDER_STEP_US, shifted, ORDER_TRIALS, cooked_shifted, ORDER_TRIALS);
        }
    }
    for (unsigned p = 0; p < ORDER_PHASES; ++p) destroy(&fixture[p]);
    printf("Key order %s USB: %s\n", side_name[master], fw->order_cooked ? (ok ? "PASS" : "FAIL") : "information only");
    return !fw->order_cooked || ok;
}
