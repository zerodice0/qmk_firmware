// SPDX-License-Identifier: GPL-2.0-or-later
#include "test_driver.hpp"
#include "test_fixture.hpp"
#include "test_keymap_key.hpp"

extern "C" {
#include "action_layer.h"

extern bool primary_enabled;
extern bool wildcard_enabled;
void set_primary_trigger(uint16_t trigger);
}

using testing::InSequence;

class KeyOverride : public TestFixture {
    void TearDown() override {
        primary_enabled  = true;
        wildcard_enabled = false;
        set_primary_trigger(KC_A);
    }
};

TEST_F(KeyOverride, first_enabled_rule_wins) {
    TestDriver driver;
    InSequence sequence;
    KeymapKey  shift(0, 0, 0, KC_LSFT);
    KeymapKey  a(0, 1, 0, KC_A);
    set_keymap({shift, a});

    EXPECT_REPORT(driver, (KC_LSFT));
    shift.press();
    run_one_scan_loop();

    EXPECT_EMPTY_REPORT(driver);
    EXPECT_REPORT(driver, (KC_B));
    EXPECT_REPORT(driver, (KC_LSFT));
    tap_key(a);

    primary_enabled = false;
    EXPECT_EMPTY_REPORT(driver);
    EXPECT_REPORT(driver, (KC_C));
    EXPECT_REPORT(driver, (KC_LSFT));
    tap_key(a);

    EXPECT_EMPTY_REPORT(driver);
    shift.release();
    run_one_scan_loop();
}

TEST_F(KeyOverride, changing_trigger_rebuilds_index) {
    TestDriver driver;
    InSequence sequence;
    KeymapKey  shift(0, 0, 0, KC_LSFT);
    KeymapKey  a(0, 1, 0, KC_A);
    KeymapKey  x(0, 2, 0, KC_X);
    set_keymap({shift, a, x});

    EXPECT_REPORT(driver, (KC_LSFT));
    shift.press();
    run_one_scan_loop();

    set_primary_trigger(KC_X);
    EXPECT_EMPTY_REPORT(driver);
    EXPECT_REPORT(driver, (KC_C));
    EXPECT_REPORT(driver, (KC_LSFT));
    tap_key(a);

    EXPECT_EMPTY_REPORT(driver);
    EXPECT_REPORT(driver, (KC_B));
    EXPECT_REPORT(driver, (KC_LSFT));
    tap_key(x);

    EXPECT_EMPTY_REPORT(driver);
    shift.release();
    run_one_scan_loop();
}

TEST_F(KeyOverride, source_layer_can_select_a_later_rule) {
    TestDriver driver;
    InSequence sequence;
    KeymapKey  shift(1, 0, 0, KC_LSFT);
    KeymapKey  a(1, 1, 0, KC_A);
    set_keymap({shift, a});
    layer_on(1);

    EXPECT_REPORT(driver, (KC_LSFT));
    shift.press();
    run_one_scan_loop();

    EXPECT_EMPTY_REPORT(driver);
    EXPECT_REPORT(driver, (KC_C));
    EXPECT_REPORT(driver, (KC_LSFT));
    tap_key(a);

    EXPECT_EMPTY_REPORT(driver);
    shift.release();
    run_one_scan_loop();
}

TEST_F(KeyOverride, merges_last_key_and_wildcard_in_rule_order) {
    TestDriver driver;
    InSequence sequence;
    KeymapKey  shift(0, 0, 0, KC_LSFT);
    KeymapKey  a(0, 1, 0, KC_A);
    set_keymap({shift, a});
    wildcard_enabled = true;

    EXPECT_REPORT(driver, (KC_A));
    a.press();
    run_one_scan_loop();

    EXPECT_EMPTY_REPORT(driver);
    EXPECT_REPORT(driver, (KC_B));
    shift.press();
    idle_for(KEY_OVERRIDE_REPEAT_DELAY + 1);

    EXPECT_REPORT(driver, (KC_LSFT));
    EXPECT_EMPTY_REPORT(driver);
    a.release();
    run_one_scan_loop();
    shift.release();
    run_one_scan_loop();

    primary_enabled = false;
    EXPECT_REPORT(driver, (KC_A));
    a.press();
    run_one_scan_loop();

    EXPECT_REPORT(driver, (KC_A, KC_D));
    shift.press();
    idle_for(KEY_OVERRIDE_REPEAT_DELAY + 1);

    EXPECT_REPORT(driver, (KC_A, KC_LSFT));
    EXPECT_REPORT(driver, (KC_A));
    EXPECT_EMPTY_REPORT(driver);
    shift.release();
    run_one_scan_loop();
    a.release();
    run_one_scan_loop();
}

TEST_F(KeyOverride, releasing_a_negative_modifier_activates_the_last_key) {
    TestDriver driver;
    InSequence sequence;
    KeymapKey  shift(0, 0, 0, KC_LSFT);
    KeymapKey  ctrl(0, 1, 0, KC_LCTL);
    KeymapKey  esc(0, 2, 0, KC_ESC);
    set_keymap({shift, ctrl, esc});

    EXPECT_REPORT(driver, (KC_LSFT));
    EXPECT_REPORT(driver, (KC_LSFT, KC_LCTL));
    EXPECT_REPORT(driver, (KC_LSFT, KC_LCTL, KC_ESC));
    shift.press();
    run_one_scan_loop();
    ctrl.press();
    run_one_scan_loop();
    esc.press();
    run_one_scan_loop();

    EXPECT_REPORT(driver, (KC_LCTL));
    EXPECT_EMPTY_REPORT(driver);
    EXPECT_REPORT(driver, (KC_GRV));
    ctrl.release();
    idle_for(KEY_OVERRIDE_REPEAT_DELAY + 1);

    EXPECT_REPORT(driver, (KC_LSFT));
    EXPECT_EMPTY_REPORT(driver);
    esc.release();
    run_one_scan_loop();
    shift.release();
    run_one_scan_loop();
}
