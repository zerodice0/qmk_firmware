// SPDX-License-Identifier: GPL-2.0-or-later

#undef QUANTUM_PAINTER_UNICODE_BINARY_SEARCH
#define qp_load_font_mem linear_load_font
#define qp_close_font linear_close_font
#define qp_textwidth linear_textwidth
#define qp_drawtext linear_drawtext
#define qp_drawtext_recolor linear_drawtext_recolor
#include QP_LINEAR_SOURCE

bool linear_lookup(painter_font_handle_t handle, uint32_t code, uint8_t *width, int32_t *position) {
    qff_font_handle_t *font = (qff_font_handle_t *)handle;
    bool               hit  = qp_drawtext_prepare_glyph_for_render(font, code, width);
    if (hit) {
        *position = qp_stream_tell(&font->stream);
    }
    return hit;
}
