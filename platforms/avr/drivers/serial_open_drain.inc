// SPDX-License-Identifier: GPL-2.0-or-later
// Included by AVR serial.c. Break, ready and alert are open drain. The
// current data sender briefly drives the rising edge before enabling pull-up.
#include <string.h>
#include <util/atomic.h>
#include <util/crc16.h>

#if !defined(__AVR_ATmega32U4__) || SOFT_SERIAL_PIN != D0 || F_CPU != 16000000UL || defined(USE_I2C) || defined(SPLIT_TRANSACTION_RPC) || defined(ENCODER_ENABLE)
#    error "SPLIT_MATRIX_NOTIFY requires fixed ATmega32U4 16 MHz PD0 transactions"
#endif

#define OD_REQUEST 0xc0
#define OD_REPLY   0x40
#define OD_ID_MASK 0x1f
#define OD_MATRIX  0x80
#define OD_FLAG    0x20
#define OD_CLASS   0xc0
#ifdef SPLIT_KEY_ORDER
#    define OD_MATRIX_COMPACT 0x00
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

static void od_write_frame(uint8_t header, const uint8_t *data, uint8_t size) {
    uint8_t crc = _crc8_ccitt_update(0, header);
    od_send(header);
    while (size--) {
        uint8_t byte = *data++;
        crc = _crc8_ccitt_update(crc, byte);
        _delay_us(7); // Receiver stores the byte and updates its CRC here.
        od_send(byte);
    }
    _delay_us(7);
    od_send(crc);
}

static bool od_read_payload(uint8_t header, uint8_t *data, uint8_t size) {
    uint8_t crc = _crc8_ccitt_update(0, header), byte;
    while (size--) {
        if (!od_read(&byte)) return false;
        *data++ = byte;
        crc = _crc8_ccitt_update(crc, byte);
    }
    return od_read(&byte) && crc == byte;
}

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
    const uint8_t frame_class = header & OD_CLASS;
#ifdef SPLIT_KEY_ORDER
    const bool compact = frame_class == OD_MATRIX_COMPACT;
    const bool matrix = frame_class == OD_MATRIX || compact;
#else
    const bool matrix = frame_class == OD_MATRIX;
#endif
    const uint8_t id = matrix ? GET_SLAVE_MATRIX_DATA : header & OD_ID_MASK;
    if (!matrix && ((header & ~OD_ID_MASK) != OD_REQUEST || id >= NUM_TOTAL_TRANSACTIONS || id == GET_SLAVE_MATRIX_DATA)) return;

    SPLIT_TABLE_STORAGE split_transaction_desc_t *trans = &split_transaction_table[id];
    const uint8_t size = matrix ? 0 : trans->initiator2target_buffer_size;
    uint8_t incoming[sizeof(split_shared_memory_t)];
    if (!od_read_payload(header, incoming, size)) return;
    uint8_t reply = OD_REPLY | id;
    uint8_t *data = split_trans_target2initiator_buffer(trans);
    if (matrix) {
        // The matrix ACK and the reply's sequence fit in the frame headers.
        split_notify_matrix_ack(header & OD_FLAG ? NOTIFY_RESYNC : header & NOTIFY_SEQ_MASK);
        od_pending = true;
        const uint8_t seq = *data++;
        reply = frame_class | (seq & NOTIFY_SEQ_MASK) | (seq & NOTIFY_PENDING ? OD_FLAG : 0);
    } else if (id == GET_SLAVE_MATRIX_CHECKSUM) {
        split_notify_matrix_probe();
    } else if (size) {
        memcpy(split_trans_initiator2target_buffer(trans), incoming, size);
        od_pending = true;
    }
#ifdef SPLIT_KEY_ORDER
    uint8_t size_out = trans->target2initiator_buffer_size - matrix;
    if (compact && !(reply & OD_FLAG)) size_out -= sizeof(split_shmem->smatrix.matrix);
    _delay_us(6);
    od_write_frame(reply, data, size_out);
#else
    _delay_us(6);
    od_write_frame(reply, data, trans->target2initiator_buffer_size - matrix);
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
    SPLIT_TABLE_STORAGE split_transaction_desc_t *trans = &split_transaction_table[id];
    uint8_t size = trans->target2initiator_buffer_size;
    uint8_t incoming[sizeof(split_shared_memory_t)], header;
    bool ok = false;
    const bool matrix = id == GET_SLAVE_MATRIX_DATA;
    const uint8_t ack = split_shmem->smatrix_ack;
#ifdef SPLIT_KEY_ORDER
    const bool compact = matrix && ack != NOTIFY_RESYNC && (ack & NOTIFY_ORDER_COMPACT);
    const uint8_t frame_class = compact ? OD_MATRIX_COMPACT : OD_MATRIX;
    const uint8_t request = matrix ? frame_class | (ack == NOTIFY_RESYNC ? OD_FLAG : ack & NOTIFY_SEQ_MASK) : OD_REQUEST | id;
#else
    const uint8_t request = matrix ? OD_MATRIX | (ack == NOTIFY_RESYNC ? OD_FLAG : ack) : OD_REQUEST | id;
#endif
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
                    od_write_frame(request, split_trans_initiator2target_buffer(trans), matrix ? 0 : trans->initiator2target_buffer_size);
#ifdef SPLIT_KEY_ORDER
                    if (matrix) split_key_order_link_at = split_key_order_clock();
                    ok = od_read(&header) && (matrix ? (header & OD_CLASS) == frame_class : header == (OD_REPLY | id));
                    if (ok) {
                        if (compact && !(header & OD_FLAG)) size -= sizeof(split_shmem->smatrix.matrix);
                        ok = od_read_payload(header, incoming + matrix, size - matrix);
                    }
#else
                    ok = od_read(&header) && (matrix ? (header & OD_CLASS) == OD_MATRIX : header == (OD_REPLY | id)) &&
                         od_read_payload(header, incoming + matrix, size - matrix);
#endif
                    if (matrix && ok) incoming[0] = (header & NOTIFY_SEQ_MASK) | (header & OD_FLAG ? NOTIFY_PENDING : 0);
                    // Let the target leave its ISR before a subsequent break.
                    _delay_us(12);
                }
            }
        }
        EIFR = _BV(INTF0);
        if (!od_pending) EIMSK |= _BV(INT0);
    }
    if (ok) memcpy(split_trans_target2initiator_buffer(trans), incoming, size);
    return ok;
}
