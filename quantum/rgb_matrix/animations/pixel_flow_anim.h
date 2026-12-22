// Copyright 2022 @filterpaper
// SPDX-License-Identifier: GPL-2.0+

#ifdef ENABLE_RGB_MATRIX_PIXEL_FLOW
RGB_MATRIX_EFFECT(PIXEL_FLOW)
#    ifdef RGB_MATRIX_CUSTOM_EFFECT_IMPLS

#        define PIXEL_FLOW_RANDOM_COLOR() ((random8() & 2) ? (rgb_t){0, 0, 0} : rgb_matrix_hsv_to_rgb((hsv_t){random8(), random8_min_max(127, 255), rgb_matrix_config.hsv.v}))

static bool PIXEL_FLOW(effect_params_t* params) {
#        ifdef RGB_MATRIX_PIXEL_FLOW_LOCAL
#            if !defined(RGB_MATRIX_SPLIT) || !defined(RGB_MATRIX_PIXEL_FLOW_LOCAL_LED_COUNT)
#                error "Local Pixel Flow state requires a split and the maximum local LED count"
#            endif
    static rgb_t led[RGB_MATRIX_PIXEL_FLOW_LOCAL_LED_COUNT];
    const uint8_t split[] = RGB_MATRIX_SPLIT;
    if (split[0] > ARRAY_SIZE(led) || RGB_MATRIX_LED_COUNT - split[0] > ARRAY_SIZE(led)) {
        return false;
    }
    const bool left     = is_keyboard_left();
    const uint8_t first = left ? 0 : split[0];
    const uint8_t end   = left ? split[0] : RGB_MATRIX_LED_COUNT;
#        else
    static rgb_t led[RGB_MATRIX_LED_COUNT];
#        endif

    static uint32_t wait_timer = 0;
    if (wait_timer > g_rgb_timer) {
        return false;
    }

    inline uint32_t interval(void) {
        return 3000 / scale16by8(qadd8(rgb_matrix_config.speed, 16), 16);
    }

    if (params->init) {
        // Clear LEDs and fill the state array
        rgb_matrix_set_color_all(0, 0, 0);
        for (uint8_t j = 0; j < RGB_MATRIX_LED_COUNT; ++j) {
#        ifdef RGB_MATRIX_PIXEL_FLOW_LOCAL
            // Consume the same PRNG draws even for LEDs on the other half.
            const rgb_t fill = PIXEL_FLOW_RANDOM_COLOR();
            if (j >= first && j < end) {
                led[j - first] = fill;
            }
#        else
            led[j] = PIXEL_FLOW_RANDOM_COLOR();
#        endif
        }
    }

    RGB_MATRIX_USE_LIMITS(led_min, led_max);
    // Light LEDs based on state array
    for (uint8_t i = led_min; i < led_max; ++i) {
        RGB_MATRIX_TEST_LED_FLAGS();
#        ifdef RGB_MATRIX_PIXEL_FLOW_LOCAL
        rgb_matrix_set_color(i, led[i - first].r, led[i - first].g, led[i - first].b);
#        else
        rgb_matrix_set_color(i, led[i].r, led[i].g, led[i].b);
#        endif
    }

    if (!rgb_matrix_check_finished_leds(led_max)) {
        // Shift LED state forward
#        ifdef RGB_MATRIX_PIXEL_FLOW_LOCAL
        const uint8_t count = led_max > first ? led_max - first : 0;
        if (count > 1) {
            memmove(led, led + 1, (count - 1) * sizeof(*led));
        }
        // Fill last LED. Earlier chunks can be entirely on the other half.
        const rgb_t fill = PIXEL_FLOW_RANDOM_COLOR();
        if (count) {
            led[count - 1] = fill;
        }
#        else
        for (uint8_t j = 0; j < led_max - 1; ++j) {
            led[j] = led[j + 1];
        }
        // Fill last LED
        led[led_max - 1] = PIXEL_FLOW_RANDOM_COLOR();
#        endif
        // Set pulse timer
        wait_timer = g_rgb_timer + interval();
    }

    return rgb_matrix_check_finished_leds(led_max);
}

#        undef PIXEL_FLOW_RANDOM_COLOR
#    endif // RGB_MATRIX_CUSTOM_EFFECT_IMPLS
#endif     // ENABLE_RGB_MATRIX_PIXEL_FLOW
