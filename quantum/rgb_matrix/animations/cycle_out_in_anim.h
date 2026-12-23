#ifdef ENABLE_RGB_MATRIX_CYCLE_OUT_IN
RGB_MATRIX_EFFECT(CYCLE_OUT_IN)
#    ifdef RGB_MATRIX_CUSTOM_EFFECT_IMPLS

#        ifndef RGB_MATRIX_PRECOMPUTED_PHASES
#            ifdef RGB_MATRIX_SHARE_DISTANCE_RUNNER
static hsv_t CYCLE_OUT_IN_math(hsv_t hsv, int16_t dx, int16_t dy, uint8_t time) {
    const uint8_t dist = sqrt16(dx * dx + dy * dy);
#            else
static hsv_t CYCLE_OUT_IN_math(hsv_t hsv, int16_t dx, int16_t dy, uint8_t dist, uint8_t time) {
#            endif
    hsv.h = 3 * dist / 2 + time;
    return hsv;
}
#        endif

bool CYCLE_OUT_IN(effect_params_t* params) {
#        if defined(RGB_MATRIX_PRECOMPUTED_PHASES)
    return effect_runner_phase(params, rgb_matrix_phase_cycle_out_in, false);
#        elif defined(RGB_MATRIX_SHARE_DISTANCE_RUNNER)
    return effect_runner_dx_dy(params, &CYCLE_OUT_IN_math);
#        else
    return effect_runner_dx_dy_dist(params, &CYCLE_OUT_IN_math);
#        endif
}

#    endif // RGB_MATRIX_CUSTOM_EFFECT_IMPLS
#endif     // ENABLE_RGB_MATRIX_CYCLE_OUT_IN
