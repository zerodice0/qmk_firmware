// SPDX-License-Identifier: GPL-2.0-or-later
// Included by AVR serial.c. Break, ready and alert are open drain. The
// current data sender briefly drives the rising edge before enabling pull-up.
#include <avr/pgmspace.h>
#include <string.h>
#include <util/atomic.h>

#if !defined(__AVR_ATmega32U4__) || SOFT_SERIAL_PIN != D0 || F_CPU != 16000000UL || defined(USE_I2C) || defined(SPLIT_TRANSACTION_RPC) || defined(ENCODER_ENABLE)
#    error "SPLIT_MATRIX_NOTIFY requires fixed ATmega32U4 16 MHz PD0 transactions"
#endif

// The CRC seed separates versions before a transaction can change state.
#define OD_REQUEST     0xe0
#define OD_GET_ROWS    0x40
#define OD_GET_EDGES   0x60
#define OD_GET_RESYNC  (OD_REQUEST | GET_SLAVE_MATRIX_DATA)
#define OD_ID_MASK     0x1f
#define OD_REQUEST_TAG 0xe0

#define OD_ROWS        0x80
#define OD_RESTART     0x40
#define OD_EDGES       0x00
#define OD_FLAG        0x20
#define OD_CLASS       0xc0
// Weight four, with pairwise distance at least four and no one-bit slip aliases.
#define OD_PROBE       0xd8
#define OD_PROBE_OK    0x33
#define OD_PROBE_EDGE  0x3c
#define OD_PROBE_RESET 0x55
#define OD_CRC_SEED    0xa7
#ifdef SPLIT_NOTIFY_MAINTENANCE
#    define OD_PROBE_SYNC 0xa6
STATIC_ASSERT((OD_PROBE_SYNC & OD_REQUEST_TAG) != OD_GET_EDGES && (OD_PROBE_SYNC & OD_REQUEST_TAG) != OD_GET_ROWS, "Sync probe must not alias a matrix request");
#    define OD_MAINTENANCE 0xff
STATIC_ASSERT(NUM_TOTAL_TRANSACTIONS <= OD_ID_MASK, "Maintenance needs a reserved transaction ID");
#endif

static bool od_master;
static volatile bool od_pending;

static inline bool od_high(void) {
    return PIND & _BV(PD0);
}

static inline __attribute__((always_inline)) void od_drive(void) {
    PORTD &= ~_BV(PD0);
    DDRD |= _BV(PD0);
}

static inline __attribute__((always_inline)) void od_release(void) {
    DDRD &= ~_BV(PD0);
    PORTD |= _BV(PD0);
}

static void od_init(void) {
    od_release();
    EICRA = (EICRA & ~_BV(ISC00)) | _BV(ISC01); // Falling edge, never low-level retriggering.
    EIFR = _BV(INTF0);
    EIMSK |= _BV(INT0);
}

void soft_serial_initiator_init(void) {
    od_master = true;
    od_init();
}

void soft_serial_target_init(void) {
    od_init();
}

bool split_notify_serial_pending(void) {
    return od_pending;
}

void split_notify_serial_clear(void) {
    od_pending = false;
}

void split_notify_serial_pulse(void) {
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        if (od_high()) {
            od_drive();
            _delay_us(2);
            od_release();
            // If the master started a break during our pulse, preserve the
            // falling edge. Its low drive outlasts the pulse by design.
            _delay_us(7);
            if (od_high()) EIFR = _BV(INTF0);
        }
    }
}

static inline __attribute__((always_inline)) bool od_wait(bool high) {
    uint8_t limit = 240;
    do {
        if (od_high() == high) return true;
    } while (--limit);
    return false;
}

// Each bit gets a fresh falling edge: clock error does not accumulate across
// a byte/frame. Nominal delays: 1 us (one) / 4.5 us (zero); sample at ~3.6 us.
static __attribute__((noinline)) void od_send(uint8_t data) {
    uint8_t bits = 8;
    do {
        if (data & 1) {
            od_drive();
            _delay_us(1);
        } else {
            od_drive();
            _delay_us(4.5);
        }
        // Only the sender may drive during the frame. Charge the wire while
        // DDRD0 is still set (two cycles), then leave it pulled up.
        PORTD |= _BV(PD0);
        DDRD &= ~_BV(PD0);
        _delay_us(3.5);
        data >>= 1;
    } while (--bits);
}

static __attribute__((noinline)) bool od_read(uint8_t *out) {
    uint8_t bits = 8, data = 0;
    do {
        if (!od_wait(false)) return false;
        _delay_us(3.4);
        data = (data >> 1) | (od_high() ? 0x80 : 0);
        if (!od_wait(true)) return false;
    } while (--bits);
    *out = data;
    return true;
}

static uint8_t od_crc(uint8_t crc, uint8_t byte) {
    static const uint8_t PROGMEM nibble[] = {
        0x00, 0x07, 0x0e, 0x09, 0x1c, 0x1b, 0x12, 0x15,
        0x38, 0x3f, 0x36, 0x31, 0x24, 0x23, 0x2a, 0x2d,
    };
    crc ^= byte;
    crc = (crc << 4) ^ pgm_read_byte(&nibble[crc >> 4]);
    return (crc << 4) ^ pgm_read_byte(&nibble[crc >> 4]);
}

static uint8_t od_write_bytes(uint8_t crc, const uint8_t *data, uint8_t size) {
    while (size--) {
        uint8_t byte = *data++;
        crc = od_crc(crc, byte);
        od_send(byte);
        _delay_us(3);
    }
    return crc;
}

static void od_write_frame(uint8_t header, const uint8_t *data, uint8_t size) {
    od_send(header);
    _delay_us(7); // The receiver parses the header before entering the payload loop.
    od_send(od_write_bytes(od_crc(OD_CRC_SEED, header), data, size));
}

static bool od_read_bytes(uint8_t *crc, uint8_t *data, uint8_t size) {
    uint8_t byte;
    while (size--) {
        if (!od_read(&byte)) return false;
        *data++ = byte;
        *crc = od_crc(*crc, byte);
    }
    return true;
}

static bool od_read_payload(uint8_t header, uint8_t *data, uint8_t size) {
    uint8_t crc = od_crc(OD_CRC_SEED, header), byte;
    return od_read_bytes(&crc, data, size) && od_read(&byte) && crc == byte;
}

#ifdef SPLIT_NOTIFY_MAINTENANCE
static bool od_checkpoint(void) {
    // INT0 stays masked while Timer0 and USB can service pending interrupts.
    sei();
    if (od_master) {
        _delay_us(18);
        cli();
        if (!od_high()) return false;
        od_drive();
        _delay_us(14);
        od_release();
    } else {
        cli();
        if (!od_wait(false)) return false;
        _delay_us(9);
        if (od_high()) return false;
    }
    return od_wait(true);
}

static uint8_t od_sync_crc(uint32_t tick, uint8_t phase) {
    // Fingerprint the implicit bytes separately from the wire error check.
    uint8_t crc = OD_MAINTENANCE;
    const uint8_t *rgb = (const uint8_t *)&split_shmem->rgb_matrix_sync;
    const uint8_t *stamp = (const uint8_t *)&tick;
    for (uint8_t i = 0; i < sizeof(rgb_matrix_sync_t); ++i) crc = od_crc(crc, rgb[i]);
    for (uint8_t i = 0; i < sizeof(tick); ++i) crc = od_crc(crc, stamp[i]);
    return od_crc(crc, phase);
}

static __attribute__((noinline)) bool od_maintenance(bool moving) {
    const uint8_t mask = EIMSK;
    EIMSK = mask & ~_BV(INT0);
    bool okay = false;
    if (od_checkpoint()) {
        const uint32_t local = timer_read32();
        const uint8_t phase = TCNT0;
        const bool pending = TIFR0 & _BV(OCF0A);
        const uint32_t tick = local + pending;
        const uint8_t fraction = pending ? TCNT0 : phase;
        uint8_t low, payload[2];
        if (od_master) {
            payload[0] = fraction;
            payload[1] = od_sync_crc(tick, fraction);
            od_write_frame(tick, payload, sizeof(payload));
            okay = od_read(&low) && low == (uint8_t)~payload[1];
        } else if (od_read(&low) && od_read_payload(low, payload, sizeof(payload))) {
            uint32_t remote;
            if (split_notify_expand_clock(tick, low, &remote) && od_sync_crc(remote, payload[0]) == payload[1]) {
                split_notify_sync_clock(remote, tick, (int16_t)payload[0] - fraction, moving);
                _delay_us(6);
                od_send(~payload[1]);
                okay = true;
            }
        }
    }
    EIFR = _BV(INTF0);
    EIMSK = mask;
    return okay;
}
#endif

static void od_target(void) {
    // Qualification also makes legacy 1 us initiator pulses and noise harmless.
    // Check continuously: sampling once could see the next legacy data bit.
    uint8_t count = 68;
    do {
        if (od_high()) return;
    } while (--count);
    if (!od_wait(true)) return; // Stuck low, or late after an interrupt blackout.

    // Acknowledge a qualified break before the initiator spends time sending
    // a frame. A break missed during WS2812 output gets no ready pulse.
    _delay_us(5);
    od_drive();
    _delay_us(14);
    od_release();
    if (!od_wait(true)) return;

    uint8_t header;
    if (!od_read(&header)) return;
    if (header == OD_PROBE
#ifdef SPLIT_NOTIFY_MAINTENANCE
        || header == OD_PROBE_SYNC
#endif
    ) {
        split_notify_matrix_probe();
        const uint8_t status = split_shmem->smatrix_probe;
        _delay_us(6);
        od_send(status == NOTIFY_RESYNC ? OD_PROBE_RESET : status ? OD_PROBE_EDGE : OD_PROBE_OK);
#ifdef SPLIT_NOTIFY_MAINTENANCE
        if (header == OD_PROBE_SYNC && !status) od_maintenance(true);
#endif
        return;
    }
    const uint8_t tag = header & OD_REQUEST_TAG;
    const bool resync = header == OD_GET_RESYNC;
#ifdef SPLIT_KEY_ORDER
    const bool compact = tag == OD_GET_EDGES;
#else
    const bool compact = false;
#endif
#ifdef SPLIT_NOTIFY_MAINTENANCE
    const bool maintenance = header == OD_MAINTENANCE;
#else
    const bool maintenance = false;
#endif
    const bool matrix = resync || tag == OD_GET_ROWS || compact || maintenance;
    const uint8_t id = matrix ? GET_SLAVE_MATRIX_DATA : header & OD_ID_MASK;
    if (!matrix && (tag != OD_REQUEST || id == GET_SLAVE_MATRIX_CHECKSUM || id >= NUM_TOTAL_TRANSACTIONS)) return;

    SPLIT_TABLE_STORAGE split_transaction_desc_t *trans = &split_transaction_table[id];
    const uint8_t size = matrix ? 0 : trans->initiator2target_buffer_size;
    uint8_t incoming[sizeof(split_shared_memory_t)];
    if (!od_read_payload(header, incoming, size)) return;
    uint8_t reply = id;
    uint8_t *data = split_trans_target2initiator_buffer(trans);
    uint8_t size_out = trans->target2initiator_buffer_size;
    if (matrix) {
        // Maintenance never acknowledges a queued transition.
        const uint8_t ack = resync ? NOTIFY_RESYNC : maintenance ? NOTIFY_SEQ_MASK + 1 : header & NOTIFY_SEQ_MASK;
        const bool reset = split_notify_matrix_ack(ack);
        od_pending = true;
        const uint8_t seq = *data++;
        const uint8_t status = (seq & NOTIFY_SEQ_MASK) | (seq & NOTIFY_PENDING ? OD_FLAG : 0);
        reply = (reset ? OD_RESTART : OD_ROWS) | status;
        --size_out;
#ifdef SPLIT_KEY_ORDER
        if (compact && !reset) {
            reply = OD_EDGES | status;
            size_out = 2;
            if (status & OD_FLAG) {
                incoming[0] = data[0];
                incoming[1] = data[1];
                incoming[2] = split_shmem->smatrix_edge;
                data = incoming;
                ++size_out;
            }
        }
#endif
    } else if (size) {
        memcpy(split_trans_initiator2target_buffer(trans), incoming, size);
        od_pending = true;
    }
    _delay_us(6);
    od_write_frame(reply, data, size_out);
#ifdef SPLIT_NOTIFY_MAINTENANCE
    if (maintenance && (reply & (OD_CLASS | OD_FLAG)) == OD_ROWS) od_maintenance(false);
#endif
}

ISR(SERIAL_PIN_INTERRUPT) {
    if (od_master) {
        od_pending = true;
        // Rearmed by the next matrix poll, not by a noise pulse train.
        EIMSK &= ~_BV(INT0);
    } else {
        od_target();
        EIFR = _BV(INTF0); // Edges inside the frame are not new breaks.
    }
}

bool soft_serial_transaction(int id) {
#ifdef SPLIT_NOTIFY_MAINTENANCE
    const bool sync_probe = id == (GET_SLAVE_MATRIX_CHECKSUM | NOTIFY_PROBE_SYNC);
    if (sync_probe) id = GET_SLAVE_MATRIX_CHECKSUM;
    uint8_t sync_status = 0;
#endif
    SPLIT_TABLE_STORAGE split_transaction_desc_t *trans = &split_transaction_table[id];
    uint8_t size = trans->target2initiator_buffer_size;
    uint8_t incoming[sizeof(split_shared_memory_t)], header;
    bool ok = false;
    const bool matrix = id == GET_SLAVE_MATRIX_DATA;
    const bool probe = id == GET_SLAVE_MATRIX_CHECKSUM;
    const uint8_t ack = split_shmem->smatrix_ack;
#ifdef SPLIT_KEY_ORDER
    const bool compact = ack & NOTIFY_ORDER_COMPACT;
#else
    const bool compact = false;
#endif
#ifdef SPLIT_NOTIFY_MAINTENANCE
    const bool maintenance = matrix && ack != NOTIFY_RESYNC && (ack & NOTIFY_MAINTENANCE);
#endif
    const uint8_t request = !matrix ? OD_REQUEST | id : ack == NOTIFY_RESYNC ? OD_GET_RESYNC :
#ifdef SPLIT_NOTIFY_MAINTENANCE
                            maintenance ? OD_MAINTENANCE :
#endif
                            (compact ? OD_GET_EDGES : OD_GET_ROWS) | (ack & NOTIFY_SEQ_MASK);
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        EIMSK &= ~_BV(INT0);
        if (matrix) od_pending = false;
        const bool idle = od_wait(true);
        if (idle) _delay_us(2); // Finish the slave's cleanup after its alert.
        if (idle && od_high()) {
            od_drive();
            _delay_us(38);
            od_release();
            if (od_wait(true) && od_wait(false)) {
                // A 2 us alert, even with a 6 us passive rise, is not READY.
                _delay_us(10);
                if (!od_high() && od_wait(true)) {
                    _delay_us(6);
                    if (probe) {
#ifdef SPLIT_NOTIFY_MAINTENANCE
                        od_send(sync_probe ? OD_PROBE_SYNC : OD_PROBE);
#else
                        od_send(OD_PROBE);
#endif
                    } else {
                        od_write_frame(request, split_trans_initiator2target_buffer(trans),
                                       matrix ? 0 : trans->initiator2target_buffer_size);
                    }
#ifdef SPLIT_KEY_ORDER
                    if (matrix) split_key_order_link_at = split_key_order_clock();
#endif
                    if (od_read(&header)) {
                        const uint8_t type = header & OD_CLASS;
                        if (probe) {
                            ok = header == OD_PROBE_OK || header == OD_PROBE_EDGE || header == OD_PROBE_RESET;
                        } else if (matrix) {
                            const uint8_t expected = ack == NOTIFY_RESYNC ? OD_RESTART : compact ? OD_EDGES : OD_ROWS;
                            if (type == expected || type == OD_RESTART) {
#ifdef SPLIT_KEY_ORDER
                                if (type == OD_EDGES) size = header & OD_FLAG ? 4 : 3;
#endif
                                ok = od_read_payload(header, incoming + 1, size - 1);
                            }
                        } else {
                            ok = header == id && od_read_payload(header, incoming, size);
                        }
                    }
#ifdef SPLIT_NOTIFY_MAINTENANCE
                    if (sync_probe && ok && header == OD_PROBE_OK) sync_status = od_maintenance(true) ? NOTIFY_SYNC_OK : NOTIFY_SYNC_RETRY;
                    if (maintenance && !(ok && (header & (OD_CLASS | OD_FLAG)) == OD_ROWS && od_maintenance(false))) {
                        split_shmem->smatrix_ack &= ~NOTIFY_MAINTENANCE;
                    }
#endif
                    // Let the target leave its ISR before a subsequent break.
                    _delay_us(12);
                }
            }
        }
        EIFR = _BV(INTF0);
        if (!od_pending) EIMSK |= _BV(INT0);
    }
    if (!ok) return false;
    if (probe) {
        split_shmem->smatrix_probe = header == OD_PROBE_RESET ? NOTIFY_RESYNC : header == OD_PROBE_EDGE ? NOTIFY_PENDING :
#ifdef SPLIT_NOTIFY_MAINTENANCE
                                    sync_status;
#else
                                    0;
#endif
        return true;
    }
    if (matrix) {
        const uint8_t seq = header & NOTIFY_SEQ_MASK;
#ifdef SPLIT_KEY_ORDER
        if (size == 4) {
            const uint8_t edge = incoming[3];
            if (edge >= (MATRIX_ROWS / 2) * 8 || (edge & 7) >= MATRIX_COLS) return false;
            if (seq != (split_shmem->smatrix.sequence & NOTIFY_SEQ_MASK)) {
                if (seq != ((ack + 1) & NOTIFY_SEQ_MASK)) return false;
                split_shmem->smatrix.matrix[edge >> 3] ^= (matrix_row_t)1 << (edge & 7);
            }
            --size; // The edge is not part of the stored rows.
        }
#endif
        incoming[0] = seq | (header & OD_FLAG ? NOTIFY_PENDING : 0) |
                      ((header & OD_CLASS) == OD_RESTART ? NOTIFY_RESET : 0);
    }
    if (size) memcpy(split_trans_target2initiator_buffer(trans), incoming, size);
    return true;
}
