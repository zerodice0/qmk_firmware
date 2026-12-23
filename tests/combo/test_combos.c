// Copyright 2023 Stefan Kerkmann (@KarlK90)
// Copyright 2023 @filterpaper
// Copyright 2023 Nick Brassel (@tzarc)
// SPDX-License-Identifier: GPL-2.0-or-later
#include "quantum.h"

enum combos { modtest, osmshift, single_key, short_chord, long_chord, remappable };

uint16_t const modtest_combo[]    = {KC_Y, KC_U, COMBO_END};
uint16_t const osmshift_combo[]   = {KC_Z, KC_X, COMBO_END};
uint16_t const single_key_combo[] = {KC_A, COMBO_END};
uint16_t const short_chord_keys[] = {KC_D, KC_E, COMBO_END};
uint16_t const long_chord_keys[]  = {KC_D, KC_E, KC_F, COMBO_END};
uint16_t const original_keys[]    = {KC_G, KC_H, COMBO_END};
uint16_t const changed_keys[]     = {KC_G, KC_J, COMBO_END};

// clang-format off
combo_t key_combos[] = {
    [modtest]     = COMBO(modtest_combo, RSFT_T(KC_SPACE)),
    [osmshift]    = COMBO(osmshift_combo, OSM(MOD_LSFT)),
    [single_key]  = COMBO(single_key_combo, KC_B),
    [short_chord] = COMBO(short_chord_keys, KC_S),
    [long_chord]  = COMBO(long_chord_keys, KC_L),
    [remappable]  = COMBO(original_keys, KC_R),
};
// clang-format on

void remap_combo(bool changed) {
    key_combos[remappable].keys = changed ? changed_keys : original_keys;
#ifdef COMBO_KEY_INDEX
    combo_rebuild_key_index();
#endif
}
