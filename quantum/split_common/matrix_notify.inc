// SPDX-License-Identifier: GPL-2.0-or-later
// Included by transactions.c for the AVR open-drain change notification link.
#include <util/atomic.h>

#define NOTIFY_HEARTBEAT_MS 80
#define NOTIFY_HELD_POLL_MS 8
#define NOTIFY_RETRY_MS 1
#define NOTIFY_MAX_AGE_MS 120
#define NOTIFY_RING_SIZE 16
#define NOTIFY_REFRESH_TIMER 1
#define NOTIFY_REFRESH_RGB 2

STATIC_ASSERT(MATRIX_ROWS <= 32 && MATRIX_COLS <= 8, "Notification events need at most 16 local rows and 8 columns");

// A snapshot stays immutable until the master echoes its sequence. Keep the
// intervening edges, even if a key is already up when the master finally reads.
// Lease expiry or overflow drops the history, not the current held state.
static struct {
    matrix_row_t live[MATRIX_ROWS / 2];
    uint8_t ring[NOTIFY_RING_SIZE];
    uint8_t head, size;
    bool synced;
    volatile uint16_t last_contact;
    uint16_t last_pulse;

    uint16_t last_poll;
    bool retry, held, defer;
    uint8_t refresh;
#ifdef WS2812_FRAME_DELTA
    bool refresh_frame;
#endif
} notify;
static uint8_t notify_ack = NOTIFY_RESYNC;

#ifdef SPLIT_NOTIFY_MAINTENANCE
bool rgb_matrix_notify_static(void);
static bool notify_rgb_sync_dirty(void);
static uint32_t notify_clock_at;
static uint16_t notify_rgb_full_at;
#endif

#ifdef SPLIT_KEY_ORDER
#    define ORDER_MAX_WAIT 100 // 6.4 ms in Timer3 ticks
#    define ORDER_UNKNOWN UINT8_MAX
#    define ORDER_SCAN_UNKNOWN 0x7f
#    define ORDER_MORE 0x80
#    define ORDER_REFRESH_MS 1000
// The two roles are exclusive. On the target preserve a timestamp per queued
// edge; on the initiator preserve the first local snapshot while it waits.
static union {
    struct {
        uint16_t stamp[NOTIFY_RING_SIZE], edge, scan;
        bool timed, stale;
    } target;
    struct {
        matrix_row_t local[MATRIX_ROWS / 2];
        uint16_t local_at, changed_at, remote_at, last_full;
        bool local_pending, overflow, covered, poll_now;
        bool remote_pending, remote_timed, ready, waking, fresh;
    } master;
} order;
matrix_row_t order_cooked[MATRIX_ROWS / 2];
volatile uint16_t split_key_order_scan_at;
uint16_t split_key_order_link_at;

static uint8_t order_age(uint16_t now, uint16_t then) {
    const uint16_t age = now - then;
    return age < ORDER_UNKNOWN ? age : ORDER_UNKNOWN;
}

bool split_key_order_pending(void) {
    return order.master.local_pending || order.master.remote_pending;
}

void split_key_order_waking(bool waking) {
    order.master.waking = waking;
    order.master.ready = false;
    order.master.poll_now = !waking;
}

static void order_queue_local(uint16_t stamp) {
    memcpy(order.master.local, order_cooked, sizeof(order.master.local));
    order.master.local_at = stamp;
    order.master.local_pending = true;
    order.master.covered = !order.master.ready;
    order.master.poll_now = true;
}

void split_key_order_local_edge(void) {
    const uint16_t now = split_key_order_clock();
    if (!order.master.local_pending) {
        order_queue_local(now);
    } else {
        // Keep the first snapshot intact even if the new scan releases a key
        // in it. Publish the old snapshot, then reuse its slot for this scan.
        order.master.changed_at = now;
        order.master.overflow = true;
    }
}

static bool order_wants_poll(void) {
    // A waking master cannot be ready.
    return order.master.ready && order.master.local_pending &&
           !order.master.covered && !order.master.remote_pending;
}

static void order_receive(bool full_rows, uint16_t now) {
    const uint8_t seq = split_shmem->smatrix.sequence & NOTIFY_SEQ_MASK;
    const uint8_t scan = split_shmem->smatrix.scan_age;
    const uint8_t scan_age = scan & ~ORDER_MORE;
    const uint8_t edge_age = split_shmem->smatrix.edge_age;
    const uint16_t anchor = split_key_order_link_at;
    if (order.master.local_pending && order.master.ready) {
        // The watermark alone cannot cover older entries behind this reply.
        order.master.covered = !(scan & ORDER_MORE) && scan_age != ORDER_SCAN_UNKNOWN &&
                               (int16_t)(anchor - scan_age - order.master.local_at) > 1;
    }
    if (seq != notify_ack) {
        order.master.remote_pending = true;
        order.master.remote_at = anchor - edge_age;
        order.master.remote_timed = edge_age != ORDER_UNKNOWN && order.master.ready;
    }
    order.master.ready = !order.master.waking;
    order.master.fresh = full_rows;
    if (full_rows) order.master.last_full = now;
}

static void order_publish_local(matrix_row_t local[]) {
    if (order.master.overflow) {
        memcpy(local, order.master.local, sizeof(order.master.local));
        order.master.overflow = false;
        order_queue_local(order.master.changed_at);
        return;
    }

    // Preserve QMK's existing row/column order within a single local scan.
    uint8_t row = 0;
    for (; row < MATRIX_ROWS / 2; ++row) {
        const matrix_row_t diff = local[row] ^ order.master.local[row];
        if (!diff) continue;
        const matrix_row_t edge = diff & -diff;
        local[row++] ^= edge;
        if (diff != edge) return;
        break;
    }
    for (; row < MATRIX_ROWS / 2; ++row) {
        if (local[row] != order.master.local[row]) return;
    }
    order.master.local_pending = false;
}

bool split_key_order_publish(matrix_row_t local[], matrix_row_t remote[], const matrix_row_t slave[], bool connected) {
    // Keep one address base so AVR can use two-byte displacement loads and stores.
    __typeof__(order.master) *master = &order.master;
    asm("" : "+b"(master));
    bool changed = false;
    if (!connected) {
        // Do not republish the old snapshot before the new session is read.
        master->ready = false;
        master->remote_pending = false;
        master->fresh = false;
        notify_ack = NOTIFY_RESYNC;
        for (uint8_t row = 0; row < MATRIX_ROWS / 2; ++row) {
            changed |= remote[row] != 0;
            remote[row] = 0;
        }
    } else if (master->fresh) {
        master->fresh = false;
        // The full snapshot can repair a bad published row even if no new
        // edge changed its sequence. A repair has no event timestamp.
        if (!master->remote_pending && memcmp(remote, slave, sizeof(master->local))) {
            master->remote_pending = true;
            master->remote_timed = false;
        }
    }
    if (!(master->local_pending || master->remote_pending)) return changed;
    if (master->waking) {
        // The suspend code records the entire matrix as wakeup keys.
        if (master->remote_pending) {
            master->remote_pending = false;
            notify_ack = split_shmem->smatrix.sequence & NOTIFY_SEQ_MASK;
            memcpy(remote, slave, sizeof(master->local));
        }
        if (master->local_pending) {
            // A press held since before suspend can meet its release here.
            // Show the press first, then queue the newer snapshot.
            memcpy(local, master->local, sizeof(master->local));
            master->local_pending = false;
            if (master->overflow) {
                master->overflow = false;
                order_queue_local(master->changed_at);
            }
        }
        return true;
    }
    const uint16_t now = split_key_order_clock();
    const bool local_wait = master->local_pending && connected && master->ready &&
                            !(master->remote_pending && !master->remote_timed) &&
                            (uint16_t)(now - master->local_at) < ORDER_MAX_WAIT;
    // Equal quantized timestamps have no recoverable order. Prefer the edge
    // already in flight from the peer instead of defaulting to the USB half.
    const bool remote_first = master->remote_pending &&
                              (!master->local_pending ||
                               (local_wait && master->remote_timed && (int16_t)(master->remote_at - master->local_at) <= 0));
    if (!master->overflow && remote_first) {
        // If the reply includes something newer than our last scan, give our
        // scanner one chance to discover older local input before ACKing it.
        if (master->remote_timed && (int16_t)(split_key_order_scan_at - master->remote_at) <= 1 &&
            (uint16_t)(now - split_key_order_link_at) < ORDER_MAX_WAIT) return changed;
        master->remote_pending = false;
        notify_ack = split_shmem->smatrix.sequence & NOTIFY_SEQ_MASK;
        if (memcmp(remote, slave, sizeof(master->local))) {
            memcpy(remote, slave, sizeof(master->local));
            return true;
        }
    }
    if (master->local_pending && (master->overflow || !local_wait || master->covered ||
                                 (master->remote_pending && master->remote_timed))) {
        order_publish_local(local);
        return true;
    }
    return changed;
}
#endif

static void notify_refresh_peer(void) {
    notify.refresh = NOTIFY_REFRESH_TIMER | NOTIFY_REFRESH_RGB;
}

#ifdef SPLIT_NOTIFY_MAINTENANCE
static void notify_audit(uint16_t now) {
    // A full exchange bounds recovery even for a matching fingerprint.
    if ((uint16_t)(now - notify_rgb_full_at) >= 8000) notify_refresh_peer();
}
#endif

void split_notify_copy_matrix(matrix_row_t *matrix) {
    if (matrix != split_shmem->smatrix.matrix) {
        memcpy(matrix, split_shmem->smatrix.matrix, sizeof(split_shmem->smatrix.matrix));
    }
}

// Keep the full 16-bit elapsed time even when each interval fits in a byte.
#if SPLIT_CONNECTION_CHECK_TIMEOUT <= UINT8_MAX
static uint8_t notify_poll_interval(void) {
#else
static uint16_t notify_poll_interval(void) {
#endif
    if (!is_transport_connected()) return SPLIT_CONNECTION_CHECK_TIMEOUT;
    if (notify.retry || (split_shmem->smatrix.sequence & NOTIFY_PENDING) || split_notify_serial_pending()) return NOTIFY_RETRY_MS;
#ifdef SPLIT_KEY_ORDER
    if (order_wants_poll()) return NOTIFY_RETRY_MS;
#endif
    return notify.held ? NOTIFY_HELD_POLL_MS : NOTIFY_HEARTBEAT_MS;
}

static bool split_notify_master_due(uint16_t now) {
#ifdef SPLIT_KEY_ORDER
    if (order.master.poll_now &&
        (order.master.ready ? order_wants_poll() :
                              !order.master.waking && !order.master.local_pending && is_transport_connected())) return true;
#endif
    return TIMER_DIFF_16(now, notify.last_poll) >= notify_poll_interval();
}

bool split_notify_skip_sleep(void) {
    // INT0 can have been serviced while the main loop was already awake.
    return split_notify_serial_pending() && (!is_keyboard_master() || split_notify_master_due(timer_read()));
}

bool split_notify_reuse_matrix(void) {
    return notify.retry && !split_notify_master_due(timer_read());
}

static bool slave_matrix_handlers_master(matrix_row_t master_matrix[], matrix_row_t slave_matrix[]) {
    const uint16_t now = timer_read();
    if (split_notify_master_due(now)
#ifdef SPLIT_KEY_ORDER
        && !order.master.remote_pending
#endif
    ) {
        __typeof__(notify) *state = &notify;
        asm("" : "+b"(state));
        state->last_poll = now;
        const bool connected = is_transport_connected();
        // A held remote key needs a prompt release even if LED output masks
        // more than one alert. Read the state directly on the shorter cadence.
        bool full = !connected || state->retry || state->held || split_notify_serial_pending() || (split_shmem->smatrix.sequence & NOTIFY_PENDING);
#ifdef SPLIT_KEY_ORDER
        // Normal key traffic can use shorter replies. Periodically repair
        // even an unchanged sequence whose rows were corrupted in transit.
        uint16_t refresh_ms = ORDER_REFRESH_MS;
#    ifdef SPLIT_NOTIFY_MAINTENANCE
        const bool steady = rgb_matrix_notify_static();
        const bool maintenance = order.master.ready && !state->refresh && steady;
        if (maintenance) refresh_ms -= NOTIFY_HEARTBEAT_MS - 1;
#    endif
        const bool refresh_rows = !order.master.ready || TIMER_DIFF_16(now, order.master.last_full) >= refresh_ms;
#    ifdef SPLIT_NOTIFY_MAINTENANCE
        const bool upkeep = maintenance && refresh_rows;
#    endif
        full |= refresh_rows || order_wants_poll();
        order.master.poll_now = false;
#endif
        if (!full) {
            uint8_t id = GET_SLAVE_MATRIX_CHECKSUM;
#ifdef SPLIT_NOTIFY_MAINTENANCE
            if (!steady && !state->refresh && (SREG & _BV(SREG_I)) &&
                TIMER_DIFF_16(now, (uint16_t)notify_clock_at) >= 60 &&
                timer_elapsed32(notify_clock_at) <= NOTIFY_SYNC_LEASE_MS && !notify_rgb_sync_dirty()) id |= NOTIFY_PROBE_SYNC;
#endif
            if (!soft_serial_transaction(id)) {
                state->retry = true;
                goto done;
            }
            const uint8_t status = split_shmem->smatrix_probe;
            full = status & NOTIFY_PENDING;
#ifdef SPLIT_NOTIFY_MAINTENANCE
            if (status == NOTIFY_SYNC_OK) notify_clock_at = timer_read32();
            if (status == NOTIFY_SYNC_RETRY) notify_refresh_peer();
            notify_audit(now);
#endif
            if (status == NOTIFY_RESYNC) {
                notify_ack = NOTIFY_RESYNC;
#ifdef SPLIT_KEY_ORDER
                order.master.ready = false;
#endif
                notify_refresh_peer();
            }
        }
        if (full) {
            uint8_t ack = connected ? notify_ack : NOTIFY_RESYNC;
#ifdef SPLIT_KEY_ORDER
            if (ack != NOTIFY_RESYNC) {
                if (!refresh_rows && !state->retry) ack |= NOTIFY_ORDER_COMPACT;
#    ifdef SPLIT_NOTIFY_MAINTENANCE
                if (upkeep && !state->retry && !order.master.local_pending && !state->held &&
                    (SREG & _BV(SREG_I)) && timer_elapsed32(notify_clock_at) <= NOTIFY_SYNC_LEASE_MS &&
                    !notify_rgb_sync_dirty()) ack |= NOTIFY_MAINTENANCE;
#    endif
            }
#endif
            split_shmem->smatrix_ack = ack;
            bool okay = soft_serial_transaction(GET_SLAVE_MATRIX_DATA);
            // A 34-LED WS2812 flush hides the peer for about 1 ms. Ask again
            // as soon as it can answer; interrupts stay enabled between tries.
            // Subsequent failures return to the normal retry cadence.
            if (!okay && connected && !state->retry) {
#ifdef SPLIT_KEY_ORDER
                if (ack != NOTIFY_RESYNC) split_shmem->smatrix_ack = ack &= NOTIFY_SEQ_MASK;
#endif
                for (uint8_t tries = 5; tries && !okay; --tries) {
                    wait_us(200);
                    okay = soft_serial_transaction(GET_SLAVE_MATRIX_DATA);
                }
            }
            state->retry = !okay;
            if (okay) {
                const bool reset = split_shmem->smatrix.sequence & NOTIFY_RESET;
                if (reset) {
                    notify_ack = NOTIFY_RESYNC;
                    notify_refresh_peer();
#ifdef WS2812_FRAME_DELTA
                    rgb_matrix_request_full_flush();
#endif
                    state->defer = true;
#ifdef SPLIT_WATCHDOG_ENABLE
                    split_watchdog_update(false);
#endif
#ifdef SPLIT_KEY_ORDER
                    order.master.ready = false;
#endif
                }
#ifdef SPLIT_KEY_ORDER
                order_receive(reset || !(ack & NOTIFY_ORDER_COMPACT), now);
#    ifdef SPLIT_NOTIFY_MAINTENANCE
                if (upkeep && !reset) {
                    if (ack & split_shmem->smatrix_ack & NOTIFY_MAINTENANCE) {
                        notify_clock_at = timer_read32();
                    } else {
                        notify_refresh_peer();
                        if (split_key_order_pending() && !notify_rgb_sync_dirty()) state->defer = true;
                    }
                }
                notify_audit(now);
#    endif
#else
                notify_ack = split_shmem->smatrix.sequence & NOTIFY_SEQ_MASK;
#endif
                matrix_row_t held = 0;
                for (uint8_t row = 0; row < MATRIX_ROWS / 2; ++row) held |= split_shmem->smatrix.matrix[row];
                state->held = held != 0;
            }
        }
    }
done:
    split_notify_copy_matrix(slave_matrix);
    return !notify.retry;
}

static uint8_t notify_advance(uint8_t seq) {
    if (!notify.size) {
#ifdef SPLIT_KEY_ORDER
        // All queued history was acknowledged; future edges have fresh ages.
        order.target.stale = false;
        order.target.timed = false;
#endif
        return seq & NOTIFY_SEQ_MASK;
    }
    const uint8_t edge = notify.ring[notify.head];
#ifdef SPLIT_KEY_ORDER
    order.target.edge = order.target.stamp[notify.head];
    order.target.timed = true;
    split_shmem->smatrix_edge = edge;
#endif
    notify.head = (notify.head + 1) & (NOTIFY_RING_SIZE - 1);
    --notify.size;
    split_shmem->smatrix.matrix[edge >> 3] ^= (matrix_row_t)1 << (edge & 7);
    return ((seq + 1) & NOTIFY_SEQ_MASK) | NOTIFY_PENDING;
}

// Called only by the target ISR. A heartbeat cannot renew an expired lease.
void split_notify_matrix_probe(void) {
    const uint16_t now = timer_read();
    if (notify.synced && (uint16_t)(now - notify.last_contact) < NOTIFY_MAX_AGE_MS) {
        split_shmem->smatrix_probe = split_shmem->smatrix.sequence & NOTIFY_PENDING;
        notify.last_contact = now;
    } else {
        split_shmem->smatrix_probe = NOTIFY_RESYNC;
    }
}

// Called only from the target ISR after validating the complete request.
bool split_notify_matrix_ack(uint8_t ack) {
    const uint16_t now = timer_read();
    uint8_t seq = split_shmem->smatrix.sequence;
    const bool reset = !notify.synced || ack == NOTIFY_RESYNC || (uint16_t)(now - notify.last_contact) >= NOTIFY_MAX_AGE_MS;
    if (reset) {
        notify.synced = true;
        notify.size = 0;
#ifdef WS2812_FRAME_DELTA
        notify.refresh_frame = true;
#endif
#ifdef SPLIT_KEY_ORDER
        order.target.timed = false;
        order.target.stale = false;
#endif
        memcpy(split_shmem->smatrix.matrix, notify.live, sizeof(notify.live));
        seq = ((ack + 1) & NOTIFY_SEQ_MASK) | NOTIFY_PENDING | NOTIFY_RESET;
#ifdef SPLIT_WATCHDOG_ENABLE
        split_shmem->watchdog_pinged = true;
#endif
    } else if (ack == (seq & NOTIFY_SEQ_MASK)) {
        seq = notify_advance(seq);
    }
    split_shmem->smatrix.sequence = seq;
    notify.last_contact = now;
#ifdef SPLIT_KEY_ORDER
    const uint16_t anchor = split_key_order_clock();
    // The all-rows-low idle detector can certify a scan without waiting for
    // the target's next Timer0 wake. If any column is low, require a full scan.
    uint8_t scan_age = order_age(anchor, order.target.scan);
    if (split_key_order_idle_rows()) scan_age = split_key_order_idle_clear() ? 0 : ORDER_SCAN_UNKNOWN;
    if (scan_age > ORDER_SCAN_UNKNOWN) scan_age = ORDER_SCAN_UNKNOWN;
    split_shmem->smatrix.scan_age = scan_age | (notify.size ? ORDER_MORE : 0);
    const uint8_t edge_age = order.target.timed ? order_age(anchor, order.target.edge) : ORDER_UNKNOWN;
    // An unacknowledged event can outlive the capture counter during a
    // one-way failure. Once its age saturates, do not revive wrapped times.
    if (order.target.timed && edge_age == ORDER_UNKNOWN) order.target.stale = true;
    split_shmem->smatrix.edge_age = order.target.stale ? ORDER_UNKNOWN : edge_age;
#endif
    return seq & NOTIFY_RESET;
}

#ifdef KEYBOARD_IDLE_SCHEDULER
uint8_t split_notify_idle_budget(uint16_t now) {
    if (is_keyboard_master()) {
        if (notify.defer) return 0;
#ifdef SPLIT_KEY_ORDER
        if (split_key_order_pending()) return 0;
#endif
        const uint16_t interval = notify_poll_interval();
        const uint16_t elapsed = TIMER_DIFF_16(now, notify.last_poll);
        if (elapsed >= interval) return 0;
#if SPLIT_CONNECTION_CHECK_TIMEOUT <= 100
        return interval - elapsed;
#else
        return interval - elapsed < 100 ? interval - elapsed : 100;
#endif
    }
    if (split_shmem->smatrix.sequence & NOTIFY_PENDING) return TIMER_DIFF_16(now, notify.last_pulse) < NOTIFY_RETRY_MS;
    return 100;
}
#endif

static void slave_matrix_handlers_slave(matrix_row_t master_matrix[], matrix_row_t slave_matrix[]) {
#ifdef WS2812_FRAME_DELTA
    bool refresh_frame;
#endif
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        split_notify_serial_clear();
#ifdef WS2812_FRAME_DELTA
        refresh_frame = notify.refresh_frame;
        notify.refresh_frame = false;
#endif
        if (memcmp(notify.live, slave_matrix, sizeof(notify.live))) {
#ifdef SPLIT_KEY_ORDER
            const uint16_t stamp = split_key_order_clock();
#endif
            // Preserve edge order relative to the last recorded state. Each
            // queued entry toggles exactly one bit of the published snapshot.
            if (notify.synced) {
                for (uint8_t row = 0; row < MATRIX_ROWS / 2; ++row) {
                    uint8_t diff = notify.live[row] ^ slave_matrix[row];
                    for (uint8_t col = 0; diff; ++col, diff >>= 1) {
                        if (!(diff & 1)) continue;
                        if (notify.size == NOTIFY_RING_SIZE) {
                            notify.synced = false;
                            break;
                        }
                        const uint8_t tail = (notify.head + notify.size) & (NOTIFY_RING_SIZE - 1);
#ifdef SPLIT_KEY_ORDER
                        order.target.stamp[tail] = stamp;
#endif
                        notify.ring[tail] = (row << 3) | col;
                        ++notify.size;
                    }
                    if (!notify.synced) break;
                }
            }
            memcpy(notify.live, slave_matrix, sizeof(notify.live));
            if (!notify.synced) {
                // Ask the reader for a fresh snapshot; no stale edges to replay.
                split_shmem->smatrix.sequence = NOTIFY_PENDING;
            } else if (!(split_shmem->smatrix.sequence & NOTIFY_PENDING)) {
                // There is no outstanding read: publish the first edge now.
                split_shmem->smatrix.sequence = notify_advance(split_shmem->smatrix.sequence);
            }
        }
#ifdef SPLIT_KEY_ORDER
        order.target.scan = split_key_order_scan_at;
#endif
        if (timer_elapsed(notify.last_contact) >= NOTIFY_MAX_AGE_MS) {
            notify.synced = false;
            notify.size = 0;
            split_shmem->smatrix.sequence &= NOTIFY_SEQ_MASK;
        }
    }
#ifdef WS2812_FRAME_DELTA
    if (refresh_frame) rgb_matrix_request_full_flush();
#endif
    if ((split_shmem->smatrix.sequence & NOTIFY_PENDING) && timer_elapsed(notify.last_pulse) >= NOTIFY_RETRY_MS) {
        notify.last_pulse = timer_read();
        split_notify_serial_pulse();
    }
}

#define TRANSACTIONS_SLAVE_MATRIX_MASTER() do { if (!slave_matrix_handlers_master(master_matrix, slave_matrix)) return false; } while (0)
#define TRANSACTIONS_SLAVE_MATRIX_SLAVE() slave_matrix_handlers_slave(master_matrix, slave_matrix)
#define TRANSACTIONS_SLAVE_MATRIX_REGISTRATIONS \
    [GET_SLAVE_MATRIX_CHECKSUM] = trans_target2initiator_initializer(smatrix_probe), \
    [GET_SLAVE_MATRIX_DATA] = {1, offsetof(split_shared_memory_t, smatrix_ack), sizeof(split_slave_matrix_sync_t), offsetof(split_shared_memory_t, smatrix)},
