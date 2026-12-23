#include <limits.h>
#include <stdint.h>

#include "keyboard.h"
#include "action.h"
#include "encoder.h"
#include "util.h"
#include "action_layer.h"

#if defined(ACTION_MO_OSM_ONLY) && !defined(MAGIC_ENABLE)
#    include "keymap_common.h"
#endif

/** \brief Default Layer State
 */
layer_state_t default_layer_state = 0;

/** \brief Default Layer State Set At user Level
 *
 * Run user code on default layer state change
 */
__attribute__((weak)) layer_state_t default_layer_state_set_user(layer_state_t state) {
    return state;
}

/** \brief Default Layer State Set At Keyboard Level
 *
 *  Run keyboard code on default layer state change
 */
__attribute__((weak)) layer_state_t default_layer_state_set_kb(layer_state_t state) {
    return default_layer_state_set_user(state);
}

/** \brief Default Layer State Set At Module Level
 *
 * Run module code on default layer state change
 */
__attribute__((weak)) layer_state_t default_layer_state_set_modules(layer_state_t state) {
    return state;
}

/** \brief Default Layer State Set
 *
 * Static function to set the default layer state, prints debug info and clears keys
 */
static void default_layer_state_set(layer_state_t state) {
    state = default_layer_state_set_modules(state);
    state = default_layer_state_set_kb(state);
    ac_dprintf("default_layer_state: ");
    default_layer_debug();
    ac_dprintf(" to ");
    default_layer_state = state;
    default_layer_debug();
    ac_dprintf("\n");
#if defined(STRICT_LAYER_RELEASE)
    clear_keyboard_but_mods(); // To avoid stuck keys
#elif defined(SEMI_STRICT_LAYER_RELEASE)
    clear_keyboard_but_mods_and_keys(); // Don't reset held keys
#endif
}

/** \brief Default Layer Print
 *
 * Print out the hex value of the 32-bit default layer state, as well as the value of the highest bit.
 */
void default_layer_debug(void) {
    ac_dprintf("%08lX(%u)", (uint32_t)default_layer_state, get_highest_layer(default_layer_state));
}

/** \brief Default Layer Set
 *
 * Sets the default layer state.
 */
void default_layer_set(layer_state_t state) {
    default_layer_state_set(state);
}

#ifndef NO_ACTION_LAYER
/** \brief Default Layer Or
 *
 * Turns on the default layer based on matching bits between specified layer and existing layer state
 */
void default_layer_or(layer_state_t state) {
    default_layer_state_set(default_layer_state | state);
}
/** \brief Default Layer And
 *
 * Turns on default layer based on matching enabled bits between specified layer and existing layer state
 */
void default_layer_and(layer_state_t state) {
    default_layer_state_set(default_layer_state & state);
}
/** \brief Default Layer Xor
 *
 * Turns on default layer based on non-matching bits between specified layer and existing layer state
 */
void default_layer_xor(layer_state_t state) {
    default_layer_state_set(default_layer_state ^ state);
}
#endif

#ifndef NO_ACTION_LAYER
/** \brief Keymap Layer State
 */
layer_state_t layer_state = 0;

/** \brief Layer state set user
 *
 * Runs user code on layer state change
 */
__attribute__((weak)) layer_state_t layer_state_set_user(layer_state_t state) {
    return state;
}

/** \brief Layer state set keyboard
 *
 * Runs keyboard code on layer state change
 */
__attribute__((weak)) layer_state_t layer_state_set_kb(layer_state_t state) {
    return layer_state_set_user(state);
}

/** \brief Layer state set modules
 *
 * Runs module code on layer state change
 */

__attribute__((weak)) layer_state_t layer_state_set_modules(layer_state_t state) {
    return state;
}

/** \brief Layer state set
 *
 * Sets the layer to match the specified state (a bitmask)
 */
void layer_state_set(layer_state_t state) {
    state = layer_state_set_modules(state);
    state = layer_state_set_kb(state);
    ac_dprintf("layer_state: ");
    layer_debug();
    ac_dprintf(" to ");
    layer_state = state;
    layer_debug();
    ac_dprintf("\n");
#    if defined(STRICT_LAYER_RELEASE)
    clear_keyboard_but_mods(); // To avoid stuck keys
#    elif defined(SEMI_STRICT_LAYER_RELEASE)
    clear_keyboard_but_mods_and_keys(); // Don't reset held keys
#    endif
}

/** \brief Layer clear
 *
 * Turn off all layers
 */
void layer_clear(void) {
    layer_state_set(0);
}

/** \brief Layer state is
 *
 * Return whether the given state is on (it might still be shadowed by a higher state, though)
 */
bool layer_state_is(uint8_t layer) {
    return layer_state_cmp(layer_state, layer);
}

/** \brief Layer state compare
 *
 * Used for comparing layers {mostly used for unit testing}
 */
bool layer_state_cmp(layer_state_t cmp_layer_state, uint8_t layer) {
    if (!cmp_layer_state) {
        return layer == 0;
    }
    return (cmp_layer_state & ((layer_state_t)1 << layer)) != 0;
}

/** \brief Layer move
 *
 * Turns on the given layer and turn off all other layers
 */
void layer_move(uint8_t layer) {
    layer_state_set((layer_state_t)1 << layer);
}

/** \brief Layer on
 *
 * Turns on given layer
 */
void layer_on(uint8_t layer) {
    layer_state_set(layer_state | ((layer_state_t)1 << layer));
}

/** \brief Layer off
 *
 * Turns off given layer
 */
void layer_off(uint8_t layer) {
    layer_state_set(layer_state & ~((layer_state_t)1 << layer));
}

/** \brief Layer invert
 *
 * Toggle the given layer (set it if it's unset, or unset it if it's set)
 */
void layer_invert(uint8_t layer) {
    layer_state_set(layer_state ^ ((layer_state_t)1 << layer));
}

/** \brief Layer or
 *
 * Turns on layers based on matching bits between specified layer and existing layer state
 */
void layer_or(layer_state_t state) {
    layer_state_set(layer_state | state);
}
/** \brief Layer and
 *
 * Turns on layers based on matching enabled bits between specified layer and existing layer state
 */
void layer_and(layer_state_t state) {
    layer_state_set(layer_state & state);
}
/** \brief Layer xor
 *
 * Turns on layers based on non-matching bits between specified layer and existing layer state
 */
void layer_xor(layer_state_t state) {
    layer_state_set(layer_state ^ state);
}

/** \brief Layer debug printing
 *
 * Print out the hex value of the 32-bit layer state, as well as the value of the highest bit.
 */
void layer_debug(void) {
    ac_dprintf("%08lX(%u)", (uint32_t)layer_state, get_highest_layer(layer_state));
}
#endif

#ifdef ACTION_CACHE_STATIC_KEYMAP
#    if !defined(ACTION_MO_OSM_ONLY) || defined(MAGIC_ENABLE) || defined(STRICT_LAYER_RELEASE) || defined(KEYCODE_CACHE_ENABLE) || !defined(SOURCE_LAYER_CACHE_COMPACT)
#        error "ACTION_CACHE_STATIC_KEYMAP requires static MO/OSM decoding and the compact source-layer cache"
#    endif

// Active lookups share results only for the same key and effective layer mask.
static struct {
    keypos_t      key;
    layer_state_t layers;
    uint16_t      keycode;
    uint8_t       layer;
    bool          active;
    bool          source;
} key_lookup;

void action_lookup_reset(void) {
    key_lookup.active = false;
    key_lookup.source = false;
}
#endif

#if !defined(NO_ACTION_LAYER) && !defined(STRICT_LAYER_RELEASE)
#    ifdef SOURCE_LAYER_CACHE_COMPACT
_Static_assert(MAX_LAYER_BITS <= 4 && MATRIX_ROWS * MATRIX_COLS <= UINT8_MAX, "Compact cache requires four-bit layers and an 8-bit key index");
#        ifdef ENCODER_MAP_ENABLE
#            error "SOURCE_LAYER_CACHE_COMPACT only supports matrix keys"
#        endif

// Two keys share a byte.
static uint8_t source_layers_cache[(MATRIX_ROWS * MATRIX_COLS + 1) / 2];

void update_source_layers_cache(keypos_t key, uint8_t layer) {
    if (key.row >= MATRIX_ROWS || key.col >= MATRIX_COLS) return;
#        ifdef ACTION_CACHE_STATIC_KEYMAP
    key_lookup.source = false;
#        endif
    const uint8_t entry = key.row * MATRIX_COLS + key.col;
    uint8_t *const pair = &source_layers_cache[entry / 2];
    *pair = (entry & 1) ? (*pair & 0x0F) | (layer << 4) : (*pair & 0xF0) | (layer & 0x0F);
}

uint8_t read_source_layers_cache(keypos_t key) {
    if (key.row >= MATRIX_ROWS || key.col >= MATRIX_COLS) return 0;
    const uint8_t entry = key.row * MATRIX_COLS + key.col;
    const uint8_t pair = source_layers_cache[entry / 2];
    return (entry & 1) ? pair >> 4 : pair & 0x0F;
}
#    else
/** \brief source layer cache
 */

uint8_t source_layers_cache[((MATRIX_ROWS * MATRIX_COLS) + (CHAR_BIT)-1) / (CHAR_BIT)][MAX_LAYER_BITS] = {{0}};
#    ifdef ENCODER_MAP_ENABLE
uint8_t encoder_source_layers_cache[(NUM_ENCODERS + (CHAR_BIT)-1) / (CHAR_BIT)][MAX_LAYER_BITS] = {{0}};
#    endif // ENCODER_MAP_ENABLE

/** \brief update source layers cache impl
 *
 * Updates the supplied cache when changing layers
 */
void update_source_layers_cache_impl(uint8_t layer, uint16_t entry_number, uint8_t cache[][MAX_LAYER_BITS]) {
    const uint16_t storage_idx = entry_number / (CHAR_BIT);
    const uint8_t  storage_bit = entry_number % (CHAR_BIT);
    for (uint8_t bit_number = 0; bit_number < MAX_LAYER_BITS; bit_number++) {
        cache[storage_idx][bit_number] ^= (-((layer & (1U << bit_number)) != 0) ^ cache[storage_idx][bit_number]) & (1U << storage_bit);
    }
}

/** \brief read source layers cache
 *
 * reads the cached keys stored when the layer was changed
 */
uint8_t read_source_layers_cache_impl(uint16_t entry_number, uint8_t cache[][MAX_LAYER_BITS]) {
    const uint16_t storage_idx = entry_number / (CHAR_BIT);
    const uint8_t  storage_bit = entry_number % (CHAR_BIT);
    uint8_t        layer       = 0;

    for (uint8_t bit_number = 0; bit_number < MAX_LAYER_BITS; bit_number++) {
        layer |= ((cache[storage_idx][bit_number] & (1U << storage_bit)) != 0) << bit_number;
    }

    return layer;
}

/** \brief update encoder source layers cache
 *
 * Updates the cached encoders when changing layers
 */
void update_source_layers_cache(keypos_t key, uint8_t layer) {
    if (key.row < MATRIX_ROWS && key.col < MATRIX_COLS) {
        const uint16_t entry_number = (uint16_t)(key.row * MATRIX_COLS) + key.col;
        update_source_layers_cache_impl(layer, entry_number, source_layers_cache);
    }
#    ifdef ENCODER_MAP_ENABLE
    else if (key.row == KEYLOC_ENCODER_CW || key.row == KEYLOC_ENCODER_CCW) {
        const uint16_t entry_number = key.col;
        update_source_layers_cache_impl(layer, entry_number, encoder_source_layers_cache);
    }
#    endif // ENCODER_MAP_ENABLE
}

/** \brief read source layers cache
 *
 * reads the cached keys stored when the layer was changed
 */
uint8_t read_source_layers_cache(keypos_t key) {
    if (key.row < MATRIX_ROWS && key.col < MATRIX_COLS) {
        const uint16_t entry_number = (uint16_t)(key.row * MATRIX_COLS) + key.col;
        return read_source_layers_cache_impl(entry_number, source_layers_cache);
    }
#    ifdef ENCODER_MAP_ENABLE
    else if (key.row == KEYLOC_ENCODER_CW || key.row == KEYLOC_ENCODER_CCW) {
        const uint16_t entry_number = key.col;
        return read_source_layers_cache_impl(entry_number, encoder_source_layers_cache);
    }
#    endif // ENCODER_MAP_ENABLE
    return 0;
}
#    endif // SOURCE_LAYER_CACHE_COMPACT

#    ifdef KEYCODE_CACHE_ENABLE
#        ifndef KEYCODE_CACHE_LIMIT
#            define KEYCODE_CACHE_LIMIT 10
#        endif

typedef struct historical_keycode_t {
    uint8_t  row;
    uint8_t  col;
    uint16_t keycode;
} historical_keycode_t;
static historical_keycode_t keycode_cache[KEYCODE_CACHE_LIMIT];
static uint16_t             keycode_cache_count = 0;

/** \brief find keycode cache index
 *
 * returns index of keycode_cache for given key
 */
static int16_t find_keycode_cache_index(keypos_t key) {
    for (uint16_t keycode_cache_idx = 0; keycode_cache_idx < keycode_cache_count; ++keycode_cache_idx) {
        if (keycode_cache[keycode_cache_idx].row == key.row && keycode_cache[keycode_cache_idx].col == key.col) {
            return keycode_cache_idx;
        }
    }
    return -1;
}

/** \brief add keycode cache
 *
 * add to cache of keycodes after a key is pressed down
 */
static void add_keycode_cache(keypos_t key, uint16_t keycode) {
    int16_t keycode_cache_idx = find_keycode_cache_index(key);
    if (keycode_cache_idx >= 0) {
        keycode_cache[keycode_cache_idx].keycode = keycode;
        return;
    }
    if (keycode_cache_count < KEYCODE_CACHE_LIMIT) {
        keycode_cache[keycode_cache_count].row     = key.row;
        keycode_cache[keycode_cache_count].col     = key.col;
        keycode_cache[keycode_cache_count].keycode = keycode;
        keycode_cache_count++;
    }
}

/** \brief remove keycode cache
 *
 * remove from cache of keycodes after a key is released
 */
static void remove_keycode_cache(keypos_t key) {
    int16_t keycode_cache_idx = find_keycode_cache_index(key);
    if (keycode_cache_idx >= 0) {
        keycode_cache[keycode_cache_idx] = keycode_cache[keycode_cache_count - 1];
        keycode_cache_count--;
    }
}

/** \brief read keycode cache
 *
 * reads from cache of keycodes for when a key is releasing
 */
static uint16_t read_keycode_cache(keypos_t key) {
    int16_t keycode_cache_idx = find_keycode_cache_index(key);
    if (keycode_cache_idx >= 0) {
        return keycode_cache[keycode_cache_idx].keycode;
    }
    return KC_NO;
}
#    endif

#endif

#ifdef ACTION_CACHE_STATIC_KEYMAP
static void resolve_active_key(keypos_t key) {
    const layer_state_t layers = layer_state | default_layer_state;
    if (key_lookup.active && layers == key_lookup.layers && KEYEQ(key, key_lookup.key)) return;

    if (layers > 1) {
        layer_state_t scan = layers;
        for (uint8_t i = MAX_LAYER - 1; i > 0; --i, scan <<= 1) {
            if (scan & ((layer_state_t)1 << (MAX_LAYER - 1))) {
                const uint16_t keycode = keymap_key_to_keycode(i, key);
                if (keycode != KC_TRNS) {
                    key_lookup.layer   = i;
                    key_lookup.keycode = keycode;
                    goto resolved;
                }
            }
        }
    }
    key_lookup.layer   = 0;
    key_lookup.keycode = keymap_key_to_keycode(0, key);

resolved:
    key_lookup.key    = key;
    key_lookup.layers = layers;
    key_lookup.active = true;
    key_lookup.source = false;
}

uint16_t action_lookup_active_keycode(keypos_t key) {
    resolve_active_key(key);
    return key_lookup.keycode;
}

uint16_t action_lookup_keycode(keypos_t key, bool store) {
    if (disable_action_cache) return action_lookup_active_keycode(key);
    if (store) {
        resolve_active_key(key);
        if (!key_lookup.source) {
            update_source_layers_cache(key, key_lookup.layer);
            key_lookup.source = true;
        }
    } else if (!key_lookup.source || !KEYEQ(key, key_lookup.key)) {
        const uint8_t layer = read_source_layers_cache(key);
        if (!KEYEQ(key, key_lookup.key) || !key_lookup.active || layer != key_lookup.layer) {
            key_lookup.key     = key;
            key_lookup.keycode = keymap_key_to_keycode(layer, key);
            key_lookup.active  = false;
        }
        key_lookup.source = true;
    }
    return key_lookup.keycode;
}
#endif

/** \brief Store or get action (FIXME: Needs better summary)
 *
 * Make sure the action triggered when the key is released is the same
 * one as the one triggered on press. It's important for the mod keys
 * when the layer is switched after the down event but before the up
 * event as they may get stuck otherwise.
 */
action_t store_or_get_action(bool pressed, keypos_t key) {
#ifdef ACTION_CACHE_STATIC_KEYMAP
    return action_for_keycode(action_lookup_keycode(key, pressed));
#elif !defined(NO_ACTION_LAYER) && !defined(STRICT_LAYER_RELEASE)
    if (disable_action_cache) {
        return layer_switch_get_action(key);
    }

    uint8_t layer;
#    ifdef KEYCODE_CACHE_ENABLE
    uint16_t keycode;
    bool     cache_used = false;
#    endif
    if (pressed) {
        layer = layer_switch_get_layer(key);
        update_source_layers_cache(key, layer);
#    ifdef KEYCODE_CACHE_ENABLE
        keycode = keymap_key_to_keycode(layer, key);
        if (keycode_cache_count < KEYCODE_CACHE_LIMIT) {
            add_keycode_cache(key, keycode);
            cache_used = true;
        }
#    endif
    } else {
        layer = read_source_layers_cache(key);
#    ifdef KEYCODE_CACHE_ENABLE
        keycode = read_keycode_cache(key);
        remove_keycode_cache(key);
        cache_used = (keycode != KC_NO);
#    endif
    }
#    ifndef KEYCODE_CACHE_ENABLE
    return action_for_key(layer, key);
#    else
    if (cache_used) {
        return action_for_keycode(keycode);
    } else {
        return action_for_key(layer, key);
    }
#    endif
#else
    return layer_switch_get_action(key);
#endif
}

/** \brief Layer switch get layer
 *
 * Gets the layer based on key info
 */
uint8_t layer_switch_get_layer(keypos_t key) {
#ifdef ACTION_CACHE_STATIC_KEYMAP
    resolve_active_key(key);
    return key_lookup.layer;
#elif !defined(NO_ACTION_LAYER)
#    if defined(ACTION_MO_OSM_ONLY) && !defined(MAGIC_ENABLE)
    layer_state_t layers = layer_state | default_layer_state;
    // Without remapping, only KC_TRNS decodes to ACTION_TRANSPARENT.
    for (int8_t i = MAX_LAYER - 1; i >= 0; --i, layers <<= 1) {
        if ((layers & ((layer_state_t)1 << (MAX_LAYER - 1))) && keymap_key_to_keycode(i, key) != KC_TRNS) {
            return i;
        }
    }
#    else
    action_t action;
    action.code = ACTION_TRANSPARENT;

    layer_state_t layers = layer_state | default_layer_state;
    /* check top layer first */
    for (int8_t i = MAX_LAYER - 1; i >= 0; i--) {
        if (layers & ((layer_state_t)1 << i)) {
            action = action_for_key(i, key);
            if (action.code != ACTION_TRANSPARENT) {
                return i;
            }
        }
    }
#    endif
    /* fall back to layer 0 */
    return 0;
#else
    return get_highest_layer(default_layer_state);
#endif
}

/** \brief Layer switch get layer
 *
 * Gets action code based on key position
 */
action_t layer_switch_get_action(keypos_t key) {
#ifdef ACTION_CACHE_STATIC_KEYMAP
    return action_for_keycode(action_lookup_active_keycode(key));
#else
    return action_for_key(layer_switch_get_layer(key), key);
#endif
}

#ifndef NO_ACTION_LAYER
layer_state_t update_tri_layer_state(layer_state_t state, uint8_t layer1, uint8_t layer2, uint8_t layer3) {
    layer_state_t mask12 = ((layer_state_t)1 << layer1) | ((layer_state_t)1 << layer2);
    layer_state_t mask3  = (layer_state_t)1 << layer3;
    return (state & mask12) == mask12 ? (state | mask3) : (state & ~mask3);
}

void update_tri_layer(uint8_t layer1, uint8_t layer2, uint8_t layer3) {
    layer_state_set(update_tri_layer_state(layer_state, layer1, layer2, layer3));
}
#endif
