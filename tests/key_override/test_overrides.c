// SPDX-License-Identifier: GPL-2.0-or-later
#include "quantum.h"

bool primary_enabled = true;
bool wildcard_enabled;

static key_override_t primary = {
    .trigger         = KC_A,
    .trigger_mods    = MOD_LSFT,
    .suppressed_mods = MOD_LSFT,
    .replacement     = KC_B,
    .layers          = 1,
    .options         = ko_options_default,
    .enabled         = &primary_enabled,
};

static const key_override_t wildcard = {
    .trigger         = KC_NO,
    .trigger_mods    = MOD_LSFT,
    .suppressed_mods = MOD_LSFT,
    .replacement     = KC_D,
    .layers          = 1,
    .options         = ko_option_activation_required_mod_down,
    .enabled         = &wildcard_enabled,
};

static const key_override_t secondary = ko_make_basic(MOD_LSFT, KC_A, KC_C);
static const key_override_t escape    = ko_make_with_layers_and_negmods(MOD_LSFT, KC_ESC, KC_GRV, 1, MOD_LCTL);

const key_override_t *key_overrides[] = {&primary, &wildcard, &secondary, &escape};

void set_primary_trigger(uint16_t trigger) {
    primary.trigger = trigger;
#ifdef KEY_OVERRIDE_INDEX
    key_override_rebuild_index();
#endif
}
