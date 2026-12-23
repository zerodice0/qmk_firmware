#pragma once

#ifdef RGB_MATRIX_PRECOMPUTED_PHASES
extern const uint8_t rgb_matrix_phase_cycle_out_in[] PROGMEM;
extern const uint8_t rgb_matrix_phase_cycle_out_in_dual[] PROGMEM;
extern const uint8_t rgb_matrix_phase_cycle_pinwheel[] PROGMEM;
extern const uint8_t rgb_matrix_phase_cycle_spiral[] PROGMEM;

static __attribute__((noinline)) bool effect_runner_phase(effect_params_t *params, const uint8_t *phase, bool reverse) {
    RGB_MATRIX_EFFECT_LIMITS();
    if (led_min >= led_max) return rgb_matrix_check_finished_leds(led_max);
    uint8_t time = scale16by8(g_rgb_timer, rgb_matrix_config.speed / 2);
    if (reverse) time = -time;
    hsv_t hsv = rgb_matrix_config.hsv;
    for (uint8_t i = led_min; i < led_max; ++i) {
        RGB_MATRIX_TEST_LED_FLAGS();
        hsv.h = pgm_read_byte(phase + i) + time;
        const rgb_t rgb = rgb_matrix_hsv_to_rgb(hsv);
        RGB_MATRIX_EFFECT_SET_COLOR(i, rgb);
    }
    return rgb_matrix_check_finished_leds(led_max);
}
#endif

typedef hsv_t (*dx_dy_dist_f)(hsv_t hsv, int16_t dx, int16_t dy, uint8_t dist, uint8_t time);

bool effect_runner_dx_dy_dist(effect_params_t* params, dx_dy_dist_f effect_func) {
    RGB_MATRIX_USE_LIMITS(led_min, led_max);

    uint8_t time = scale16by8(g_rgb_timer, rgb_matrix_config.speed / 2);
    for (uint8_t i = led_min; i < led_max; i++) {
        RGB_MATRIX_TEST_LED_FLAGS();
        int16_t dx   = g_led_config.point[i].x - k_rgb_matrix_center.x;
        int16_t dy   = g_led_config.point[i].y - k_rgb_matrix_center.y;
        uint8_t dist = sqrt16(dx * dx + dy * dy);
        rgb_t   rgb  = rgb_matrix_hsv_to_rgb(effect_func(rgb_matrix_config.hsv, dx, dy, dist, time));
        rgb_matrix_set_color(i, rgb.r, rgb.g, rgb.b);
    }
    return rgb_matrix_check_finished_leds(led_max);
}
