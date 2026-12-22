#ifdef ENABLE_RGB_MATRIX_CYCLE_SPIRAL
RGB_MATRIX_EFFECT(CYCLE_SPIRAL)
#    ifdef RGB_MATRIX_CUSTOM_EFFECT_IMPLS

#        ifdef RGB_MATRIX_SHARE_DISTANCE_RUNNER
static hsv_t CYCLE_SPIRAL_math(hsv_t hsv, int16_t dx, int16_t dy, uint8_t time) {
    const uint8_t dist = sqrt16(dx * dx + dy * dy);
#        else
static hsv_t CYCLE_SPIRAL_math(hsv_t hsv, int16_t dx, int16_t dy, uint8_t dist, uint8_t time) {
#        endif
    hsv.h = dist - time - atan2_8(dy, dx);
    return hsv;
}

bool CYCLE_SPIRAL(effect_params_t* params) {
#        ifdef RGB_MATRIX_SHARE_DISTANCE_RUNNER
    return effect_runner_dx_dy(params, &CYCLE_SPIRAL_math);
#        else
    return effect_runner_dx_dy_dist(params, &CYCLE_SPIRAL_math);
#        endif
}

#    endif // RGB_MATRIX_CUSTOM_EFFECT_IMPLS
#endif     // ENABLE_RGB_MATRIX_CYCLE_SPIRAL
