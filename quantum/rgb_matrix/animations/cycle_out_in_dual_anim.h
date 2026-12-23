#ifdef ENABLE_RGB_MATRIX_CYCLE_OUT_IN_DUAL
RGB_MATRIX_EFFECT(CYCLE_OUT_IN_DUAL)
#    ifdef RGB_MATRIX_CUSTOM_EFFECT_IMPLS

#        ifndef RGB_MATRIX_PRECOMPUTED_PHASES
static hsv_t CYCLE_OUT_IN_DUAL_math(hsv_t hsv, int16_t dx, int16_t dy, uint8_t time) {
    dx           = (k_rgb_matrix_center.x / 2) - abs8(dx);
    uint8_t dist = sqrt16(dx * dx + dy * dy);
    hsv.h        = 3 * dist + time;
    return hsv;
}
#        endif

bool CYCLE_OUT_IN_DUAL(effect_params_t* params) {
#        ifdef RGB_MATRIX_PRECOMPUTED_PHASES
    return effect_runner_phase(params, rgb_matrix_phase_cycle_out_in_dual, false);
#        else
    return effect_runner_dx_dy(params, &CYCLE_OUT_IN_DUAL_math);
#        endif
}

#    endif // RGB_MATRIX_CUSTOM_EFFECT_IMPLS
#endif     // ENABLE_RGB_MATRIX_CYCLE_OUT_IN_DUAL
