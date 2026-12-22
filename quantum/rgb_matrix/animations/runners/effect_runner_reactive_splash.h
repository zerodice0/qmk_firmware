#pragma once

#ifdef RGB_MATRIX_KEYREACTIVE_ENABLED

typedef hsv_t (*reactive_splash_f)(hsv_t hsv, int16_t dx, int16_t dy, uint8_t dist, uint16_t tick);

bool effect_runner_reactive_splash(uint8_t start, effect_params_t* params, reactive_splash_f effect_func) {
#ifdef RGB_MATRIX_COMPACT_EFFECTS
    if (start >= g_last_hit_tracker.count) return effect_runner_uniform(params, (hsv_t){0, 0, 0});
#endif
    RGB_MATRIX_USE_LIMITS(led_min, led_max);

    uint8_t count = g_last_hit_tracker.count;
#ifdef RGB_MATRIX_COMPACT_EFFECTS
    const uint8_t speed = qadd8(rgb_matrix_config.speed, 1);
#endif
    for (uint8_t i = led_min; i < led_max; i++) {
        RGB_MATRIX_TEST_LED_FLAGS();
        hsv_t hsv = rgb_matrix_config.hsv;
        hsv.v     = 0;
#ifdef RGB_MATRIX_REACTIVE_INDEX_ONLY
        const led_point_t point = g_led_config.point[i];
#endif
        for (uint8_t j = start; j < count; j++) {
#ifdef RGB_MATRIX_REACTIVE_INDEX_ONLY
            const led_point_t hit = g_led_config.point[g_last_hit_tracker.index[j]];
            int16_t dx = point.x - hit.x;
            int16_t dy = point.y - hit.y;
#else
            int16_t dx = g_led_config.point[i].x - g_last_hit_tracker.x[j];
            int16_t dy = g_led_config.point[i].y - g_last_hit_tracker.y[j];
#endif
            uint8_t  dist = sqrt16(dx * dx + dy * dy);
#ifdef RGB_MATRIX_COMPACT_EFFECTS
            uint16_t tick = scale16by8(g_last_hit_tracker.tick[j], speed);
#else
            uint16_t tick = scale16by8(g_last_hit_tracker.tick[j], qadd8(rgb_matrix_config.speed, 1));
#endif
            hsv           = effect_func(hsv, dx, dy, dist, tick);
        }
        hsv.v     = scale8(hsv.v, rgb_matrix_config.hsv.v);
        rgb_t rgb = rgb_matrix_hsv_to_rgb(hsv);
        rgb_matrix_set_color(i, rgb.r, rgb.g, rgb.b);
    }
    return rgb_matrix_check_finished_leds(led_max);
}

#endif // RGB_MATRIX_KEYREACTIVE_ENABLED
