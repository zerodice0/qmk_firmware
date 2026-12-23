#ifdef RGB_MATRIX_SPLIT_LOCAL_DRIVER
// Limits already exclude the other half; the offset only changes between chunks.
#    define RGB_MATRIX_EFFECT_LIMITS() \
        RGB_MATRIX_USE_LIMITS(led_min, led_max); \
        const uint8_t led_offset = led_min < WS2812_LED_COUNT ? 0 : WS2812_LED_COUNT
#    define RGB_MATRIX_EFFECT_SET_COLOR(i, rgb) rgb_matrix_set_color_local((i) - led_offset, (rgb))
#else
#    define RGB_MATRIX_EFFECT_LIMITS() RGB_MATRIX_USE_LIMITS(led_min, led_max)
#    define RGB_MATRIX_EFFECT_SET_COLOR(i, rgb) rgb_matrix_set_color((i), (rgb).r, (rgb).g, (rgb).b)
#endif

#include "effect_runner_dx_dy_dist.h"
#include "effect_runner_dx_dy.h"
#include "effect_runner_i.h"
#include "effect_runner_sin_cos_i.h"
#include "effect_runner_reactive.h"
#include "effect_runner_reactive_splash.h"
