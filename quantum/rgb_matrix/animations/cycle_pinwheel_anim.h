#ifdef ENABLE_RGB_MATRIX_CYCLE_PINWHEEL
RGB_MATRIX_EFFECT(CYCLE_PINWHEEL)
#    ifdef RGB_MATRIX_CUSTOM_EFFECT_IMPLS

#        ifndef RGB_MATRIX_PRECOMPUTED_PHASES
static hsv_t CYCLE_PINWHEEL_math(hsv_t hsv, int16_t dx, int16_t dy, uint8_t time) {
    hsv.h = atan2_8(dy, dx) + time;
    return hsv;
}
#        endif

bool CYCLE_PINWHEEL(effect_params_t* params) {
#        ifdef RGB_MATRIX_PRECOMPUTED_PHASES
    return effect_runner_phase(params, rgb_matrix_phase_cycle_pinwheel, false);
#        else
    return effect_runner_dx_dy(params, &CYCLE_PINWHEEL_math);
#        endif
}

#    endif // RGB_MATRIX_CUSTOM_EFFECT_IMPLS
#endif     // ENABLE_RGB_MATRIX_CYCLE_PINWHEEL
