// SPDX-License-Identifier: GPL-2.0-or-later

#undef NDEBUG
#include <assert.h>
#include <inttypes.h>
#include <string.h>
#include <time.h>

#include "linear.h"
#define QUANTUM_PAINTER_UNICODE_BINARY_SEARCH
#include "qp_draw_text.c"

#define MAX_GLYPHS 11172
#define GLYPH_BYTES 8
#define QUERIES 8192

typedef enum { SORTED, UNSORTED, DUPLICATE } order_t;

static qff_unicode_glyph_v1_t glyphs[MAX_GLYPHS];
static uint8_t blob[sizeof(qff_font_descriptor_v1_t) + sizeof(qff_ascii_glyph_table_v1_t) + sizeof(qff_unicode_glyph_table_v1_t) + MAX_GLYPHS * sizeof(qff_unicode_glyph_v1_t) + sizeof(qgf_palette_v1_t) + 2 * sizeof(qgf_palette_entry_v1_t) + sizeof(qgf_block_header_v1_t) + (95 + MAX_GLYPHS) * GLYPH_BYTES];
static int32_t data_start;
static uint32_t seed = 0xa35d02f9;

static uint32_t random_u32(void) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static qgf_block_header_v1_t header(uint8_t type, uint32_t length) {
    return (qgf_block_header_v1_t){.type_id = type, .neg_type_id = (uint8_t)~type, .length = length};
}

static uint32_t build_font(uint16_t count, bool ascii, bool palette, order_t order) {
    uint32_t code = ascii ? 0x10000 : 'A';
    for (uint16_t i = 0; i < count; ++i) {
        glyphs[i] = (qff_unicode_glyph_v1_t){.code_point = code, .value = ((uint32_t)(i + (ascii ? 95 : 0)) * GLYPH_BYTES << QFF_GLYPH_WIDTH_BITS) | (1 + random_u32() % 63)};
        code += 2 + random_u32() % 5;
    }
    if (order == UNSORTED) {
        qff_unicode_glyph_v1_t first = glyphs[0];
        glyphs[0]                   = glyphs[count - 1];
        glyphs[count - 1]           = first;
    } else if (order == DUPLICATE) {
        glyphs[count / 2].code_point = glyphs[count / 2 - 1].code_point;
    }

    uint8_t *out = blob + sizeof(qff_font_descriptor_v1_t);
    if (ascii) {
        qff_ascii_glyph_table_v1_t table = {.header = header(QFF_ASCII_GLYPH_DESCRIPTOR_TYPEID, sizeof(table.glyph))};
        for (uint8_t i = 0; i < 95; ++i) {
            table.glyph[i].value = ((uint32_t)i * GLYPH_BYTES << QFF_GLYPH_WIDTH_BITS) | (i % 63 + 1);
        }
        memcpy(out, &table, sizeof(table));
        out += sizeof(table);
    }
    if (count != 0) {
        size_t                bytes = count * sizeof(glyphs[0]);
        qgf_block_header_v1_t block = header(QFF_UNICODE_GLYPH_DESCRIPTOR_TYPEID, bytes);
        memcpy(out, &block, sizeof(block));
        out += sizeof(block);
        memcpy(out, glyphs, bytes);
        out += bytes;
    }
    if (palette) {
        uint32_t              bytes = 2 * sizeof(qgf_palette_entry_v1_t);
        qgf_block_header_v1_t block = header(QGF_FRAME_PALETTE_DESCRIPTOR_TYPEID, bytes);
        memcpy(out, &block, sizeof(block));
        out += sizeof(block);
        memset(out, 0, bytes);
        out += bytes;
    }
    uint32_t              pixels = (count + (ascii ? 95 : 0)) * GLYPH_BYTES;
    qgf_block_header_v1_t block  = header(QGF_FRAME_DATA_DESCRIPTOR_TYPEID, pixels);
    memcpy(out, &block, sizeof(block));
    out += sizeof(block);
    memset(out, 0, pixels);
    data_start = out - blob;

    uint32_t                 length = data_start + pixels;
    qff_font_descriptor_v1_t desc   = {
        .header              = header(QFF_FONT_DESCRIPTOR_TYPEID, sizeof(desc) - sizeof(desc.header)),
        .magic               = QFF_MAGIC,
        .qff_version         = 1,
        .total_file_size     = length,
        .neg_total_file_size = ~length,
        .line_height         = 1,
        .has_ascii_table     = ascii,
        .num_unicode_glyphs  = count,
        .format              = palette ? PALETTE_1BPP : GRAYSCALE_1BPP,
    };
    memcpy(blob, &desc, sizeof(desc));
    return length;
}

static __attribute__((noinline)) bool binary_lookup(painter_font_handle_t handle, uint32_t code, uint8_t *width, int32_t *position) {
    qff_font_handle_t *font = (qff_font_handle_t *)handle;
    bool               hit  = qp_drawtext_prepare_glyph_for_render(font, code, width);
    if (hit) {
        *position = qp_stream_tell(&font->stream);
    }
    return hit;
}

static void check_lookup(painter_font_handle_t linear, painter_font_handle_t binary, uint32_t code, uint16_t count, bool ascii) {
    const uint8_t unused = UINT8_MAX;
    uint8_t       want_width = unused, linear_width = unused, binary_width = unused;
    int32_t       want_pos = -1, linear_pos = -1, binary_pos = -1;

    if (ascii && code >= 0x20 && code < 0x7f) {
        want_width = (code - 0x20) % 63 + 1;
        want_pos   = data_start + (code - 0x20) * GLYPH_BYTES;
    } else {
        for (uint16_t i = 0; i < count; ++i) {
            if (glyphs[i].code_point == code) {
                want_width = glyphs[i].value & 63u;
                want_pos   = data_start + (glyphs[i].value >> 6);
                break;
            }
        }
    }

    bool hit = linear_lookup(linear, code, &linear_width, &linear_pos);
    assert(binary_lookup(binary, code, &binary_width, &binary_pos) == hit);
    assert(hit == (want_pos >= 0));
    assert(linear_width == want_width && binary_width == want_width);
    assert(linear_pos == want_pos && binary_pos == want_pos);
}

static void check_font(uint16_t count, bool ascii, bool palette, order_t order) {
    uint32_t       length = build_font(count, ascii, palette, order);
    const uint8_t *source = blob;
    uint8_t       *ram    = NULL;
    if (QUANTUM_PAINTER_LOAD_FONTS_TO_RAM) {
        ram = malloc(length);
        assert(ram);
        memcpy(ram, blob, length);
        source = ram;
    }

    painter_font_handle_t linear = linear_load_font(source);
    painter_font_handle_t binary = qp_load_font_mem(source);
    assert(linear && binary);
    check_lookup(linear, binary, 0, count, ascii);
    check_lookup(linear, binary, 0x10ffff, count, ascii);
    check_lookup(linear, binary, 'A', count, ascii);
    check_lookup(linear, binary, '~', count, ascii);
    if (count != 0) {
        check_lookup(linear, binary, glyphs[0].code_point, count, ascii);
        check_lookup(linear, binary, glyphs[count - 1].code_point, count, ascii);
        for (unsigned i = 0; i < 512; ++i) {
            uint32_t code = glyphs[random_u32() % count].code_point;
            check_lookup(linear, binary, code + (i % 4 == 0), count, ascii);
        }
    }
    if (order == DUPLICATE) {
        check_lookup(linear, binary, glyphs[count / 2].code_point, count, ascii);
    }
    assert(linear_close_font(linear));
    assert(qp_close_font(binary));
    free(ram);
}

static uint64_t now_ns(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) {
        abort();
    }
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static volatile uint64_t sink;

static void bench_case(uint16_t count) {
    build_font(count, false, false, SORTED);
    uint32_t points[QUERIES];
    for (unsigned i = 0; i < QUERIES; ++i) {
        points[i] = glyphs[random_u32() % count].code_point + (i % 4 == 0);
    }

    double loads[2], queries[2];
    for (int use_binary = 0; use_binary <= 1; ++use_binary) {
        painter_font_handle_t (*load)(const void *) = use_binary ? qp_load_font_mem : linear_load_font;
        bool (*close)(painter_font_handle_t) = use_binary ? qp_close_font : linear_close_font;
        bool (*lookup)(painter_font_handle_t, uint32_t, uint8_t *, int32_t *) = use_binary ? binary_lookup : linear_lookup;

        uint64_t start = now_ns();
        for (unsigned repeat = 0; repeat < 256; ++repeat) {
            painter_font_handle_t font = load(blob);
            if (!close(font)) {
                abort();
            }
        }
        loads[use_binary] = (now_ns() - start) / 256.0;

        painter_font_handle_t font = load(blob);
        uint64_t              sum  = 0;
        start                      = now_ns();
        for (unsigned repeat = 0; repeat < 3; ++repeat) {
            for (unsigned i = 0; i < QUERIES; ++i) {
                uint8_t width;
                int32_t position;
                if (lookup(font, points[i], &width, &position)) {
                    sum += width + position;
                }
            }
        }
        queries[use_binary] = (now_ns() - start) / (3.0 * QUERIES);
        sink += sum;
        if (!close(font)) {
            abort();
        }
    }
    printf("%5u %12.1f %12.1f %8.2fx %12.1f %12.1f %12.1f\n", count, queries[0], queries[1], queries[0] / queries[1], loads[0], loads[1], loads[1] - loads[0]);
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--bench") == 0) {
        puts("count  linear ns/q  binary ns/q    speed  linear load      +search        delta  (ns/load)");
        const uint16_t sizes[] = {100, 500, 2000, MAX_GLYPHS};
        for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
            bench_case(sizes[i]);
        }
        printf("checksum=%" PRIu64 "\n", sink);
        return 0;
    }

    const uint16_t sizes[] = {0, 1, 2, 100, 2000};
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        for (unsigned flags = 0; flags < 4; ++flags) {
            check_font(sizes[i], flags & 1, flags & 2, SORTED);
            if (sizes[i] >= 2) {
                check_font(sizes[i], flags & 1, flags & 2, UNSORTED);
                check_font(sizes[i], flags & 1, flags & 2, DUPLICATE);
            }
        }
    }
    puts(QUANTUM_PAINTER_LOAD_FONTS_TO_RAM ? "Painter Unicode tests passed (heap-backed font data)" : "Painter Unicode tests passed (original buffer)");
    return 0;
}
