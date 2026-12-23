// Copyright (C) 2022 @filterpaper
// SPDX-License-Identifier: GPL-2.0-or-later
// Inspired by 4x12 fractal from @GEIGEIGEIST

#ifdef ENABLE_RGB_MATRIX_PIXEL_FRACTAL
RGB_MATRIX_EFFECT(PIXEL_FRACTAL)
#    ifdef RGB_MATRIX_CUSTOM_EFFECT_IMPLS

static bool PIXEL_FRACTAL(effect_params_t *params) {
#        define MID_COL ((MATRIX_COLS + 1) / 2)
#        ifdef RGB_MATRIX_PIXEL_FRACTAL_BITS
    STATIC_ASSERT(MID_COL <= sizeof(matrix_row_t) * 8, "Pixel Fractal row does not fit in a mask");
    static matrix_row_t led[MATRIX_ROWS];
#        else
    static bool led[MATRIX_ROWS][MID_COL];
#        endif
    static uint32_t wait_timer = 0;

#        ifdef RGB_MATRIX_IDLE_FRAMES
    if (g_rgb_timer <= wait_timer && rgb_repeat_if_unchanged()) return false;
#        endif
    if (params->init) {
        rgb_matrix_set_color_all(0, 0, 0);
        memset(led, 0, sizeof(led));
    }

    RGB_MATRIX_USE_LIMITS(led_min, led_max);
#        ifdef RGB_MATRIX_COMPACT_EFFECTS
    const bool more = rgb_matrix_check_finished_leds(led_max);
#        endif

    if (g_rgb_timer > wait_timer) {
#        ifdef RGB_MATRIX_IDLE_FRAMES
        if (led_min >= led_max && rgb_matrix_check_finished_leds(led_max)) return true;
#        endif
        rgb_t rgb = rgb_matrix_hsv_to_rgb(rgb_matrix_config.hsv);
        for (uint8_t row = 0; row < MATRIX_ROWS; ++row) {
            // Light columns outward from center, mirroring each side
#        if defined(RGB_MATRIX_COMPACT_EFFECTS) && defined(RGB_MATRIX_PIXEL_FRACTAL_BITS)
            matrix_row_t bits = led[row];
            for (uint8_t col = 0; col < MID_COL; ++col, bits >>= 1) {
                rgb_t   index_rgb = (bits & 1) ? rgb : (rgb_t){0, 0, 0};
#        elif defined(RGB_MATRIX_PIXEL_FRACTAL_BITS)
            for (uint8_t col = 0; col < MID_COL; ++col) {
                rgb_t   index_rgb = (led[row] & (MATRIX_ROW_SHIFTER << col)) ? rgb : (rgb_t){0, 0, 0};
#        else
            for (uint8_t col = 0; col < MID_COL; ++col) {
                rgb_t   index_rgb = led[row][col] ? rgb : (rgb_t){0, 0, 0};
#        endif
                uint8_t l_idx     = g_led_config.matrix_co[row][col];
                uint8_t r_idx     = g_led_config.matrix_co[row][MATRIX_COLS - 1 - col];
                if (l_idx >= led_min && l_idx < led_max && HAS_ANY_FLAGS(g_led_config.flags[l_idx], params->flags)) {
                    rgb_matrix_set_color(l_idx, index_rgb.r, index_rgb.g, index_rgb.b);
                }
                if (r_idx >= led_min && r_idx < led_max && HAS_ANY_FLAGS(g_led_config.flags[r_idx], params->flags) && r_idx != l_idx) {
                    rgb_matrix_set_color(r_idx, index_rgb.r, index_rgb.g, index_rgb.b);
                }
            }
        }

        // Advance state and reset timer only on the final LED range iteration
#        ifdef RGB_MATRIX_COMPACT_EFFECTS
        if (!more) {
#        else
        if (!rgb_matrix_check_finished_leds(led_max)) {
#        endif
            for (uint8_t row = 0; row < MATRIX_ROWS; ++row) {
#        ifdef RGB_MATRIX_PIXEL_FRACTAL_BITS
                led[row] = (led[row] >> 1) | ((random8() & 3) ? 0 : MATRIX_ROW_SHIFTER << (MID_COL - 1));
#        else
                memmove(led[row], led[row] + 1, (MID_COL - 1) * sizeof(bool));
                led[row][MID_COL - 1] = !(random8() & 3);
#        endif
            }
#        ifdef RGB_MATRIX_COMPACT_EFFECTS
            wait_timer = g_rgb_timer + rgb_matrix_pixel_interval();
#        else
            wait_timer = g_rgb_timer + 3000 / scale16by8(qadd8(rgb_matrix_config.speed, 16), 16);
#        endif
        }
    }

#        ifdef RGB_MATRIX_COMPACT_EFFECTS
    return more;
#        else
    return rgb_matrix_check_finished_leds(led_max);
#        endif
}
#    endif // RGB_MATRIX_CUSTOM_EFFECT_IMPLS
#endif     // ENABLE_RGB_MATRIX_PIXEL_FRACTAL
