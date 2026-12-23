#pragma once

typedef hsv_t (*i_f)(hsv_t hsv, uint8_t i, uint8_t time);

#ifdef RGB_MATRIX_COMPACT_EFFECTS
static uint8_t effect_runner_i_time(void) {
    return scale16by8(g_rgb_timer, qadd8(rgb_matrix_config.speed / 4, 1));
}

static __attribute__((noinline)) bool effect_runner_uniform(effect_params_t *params, hsv_t hsv) {
    RGB_MATRIX_EFFECT_LIMITS();
    if (led_min >= led_max) return rgb_matrix_check_finished_leds(led_max);
    const rgb_t rgb = rgb_matrix_hsv_to_rgb(hsv);
    for (uint8_t i = led_min; i < led_max; i++) {
        RGB_MATRIX_TEST_LED_FLAGS();
        RGB_MATRIX_EFFECT_SET_COLOR(i, rgb);
    }
    return rgb_matrix_check_finished_leds(led_max);
}

#    if defined(ENABLE_RGB_MATRIX_GRADIENT_UP_DOWN) || defined(ENABLE_RGB_MATRIX_GRADIENT_LEFT_RIGHT)
static __attribute__((noinline)) bool effect_runner_gradient(effect_params_t *params, bool vertical) {
    hsv_t hsv = rgb_matrix_config.hsv;
    if (!hsv.s) return effect_runner_uniform(params, hsv);
    RGB_MATRIX_USE_LIMITS(led_min, led_max);
    uint8_t scale = scale8(64, rgb_matrix_config.speed);
    const uint8_t hue  = hsv.h;
    const uint8_t mask = vertical ? 0xF0 : 0xFF;
    RGB_MATRIX_LED_CONFIG_STORAGE uint8_t *coords =
        (RGB_MATRIX_LED_CONFIG_STORAGE uint8_t *)&g_led_config.point + (vertical ? offsetof(led_point_t, y) : offsetof(led_point_t, x));
    // Doubled scale and a masked y preserve scale*(y >> 4) with the same final shift as x.
    if (vertical) scale *= 2;
    for (uint8_t i = led_min; i < led_max; i++) {
        RGB_MATRIX_TEST_LED_FLAGS();
        const uint16_t product = (uint16_t)scale * (uint8_t)(coords[sizeof(led_point_t) * i] & mask);
        hsv.h = hue + (((uint8_t)(product >> 8) << 3) | ((uint8_t)product >> 5));
        const rgb_t rgb = rgb_matrix_hsv_to_rgb(hsv);
        rgb_matrix_set_color(i, rgb.r, rgb.g, rgb.b);
    }
    return rgb_matrix_check_finished_leds(led_max);
}
#    endif
#endif

#ifdef RGB_MATRIX_COMPACT_EFFECTS
static bool effect_runner_i_with_time(effect_params_t* params, i_f effect_func, uint8_t time) {
#else
bool effect_runner_i(effect_params_t* params, i_f effect_func) {
#endif
    RGB_MATRIX_EFFECT_LIMITS();
#ifndef RGB_MATRIX_COMPACT_EFFECTS
    uint8_t time = scale16by8(g_rgb_timer, qadd8(rgb_matrix_config.speed / 4, 1));
#endif
    for (uint8_t i = led_min; i < led_max; i++) {
        RGB_MATRIX_TEST_LED_FLAGS();
        rgb_t rgb = rgb_matrix_hsv_to_rgb(effect_func(rgb_matrix_config.hsv, i, time));
        RGB_MATRIX_EFFECT_SET_COLOR(i, rgb);
    }
    return rgb_matrix_check_finished_leds(led_max);
}

#ifdef RGB_MATRIX_COMPACT_EFFECTS
bool effect_runner_i(effect_params_t* params, i_f effect_func) {
    return effect_runner_i_with_time(params, effect_func, effect_runner_i_time());
}
#endif
