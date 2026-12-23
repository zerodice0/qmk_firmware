// Copyright 2023 Stefan Kerkmann (@KarlK90)
// Copyright 2023 @filterpaper
// SPDX-License-Identifier: GPL-2.0-or-later

#include "keyboard_report_util.hpp"
#include "keycode.h"
#include "test_common.h"
#include "test_driver.hpp"
#include "test_fixture.hpp"
#include "test_keymap_key.hpp"

using testing::_;
using testing::InSequence;

extern "C" {
#include "process_combo.h"

void remap_combo(bool changed);
}

class Combo : public TestFixture {};

TEST_F(Combo, combo_modtest_tapped) {
    TestDriver driver;
    KeymapKey  key_y(0, 0, 1, KC_Y);
    KeymapKey  key_u(0, 0, 2, KC_U);
    set_keymap({key_y, key_u});

    EXPECT_REPORT(driver, (KC_SPACE));
    EXPECT_EMPTY_REPORT(driver);
    tap_combo({key_y, key_u});
    VERIFY_AND_CLEAR(driver);
}

TEST_F(Combo, combo_modtest_held_longer_than_tapping_term) {
    TestDriver driver;
    KeymapKey  key_y(0, 0, 1, KC_Y);
    KeymapKey  key_u(0, 0, 2, KC_U);
    set_keymap({key_y, key_u});

    EXPECT_REPORT(driver, (KC_RIGHT_SHIFT));
    EXPECT_EMPTY_REPORT(driver);
    tap_combo({key_y, key_u}, TAPPING_TERM + 1);
    VERIFY_AND_CLEAR(driver);
}

TEST_F(Combo, combo_osmshift_tapped) {
    TestDriver driver;
    KeymapKey  key_z(0, 0, 1, KC_Z);
    KeymapKey  key_x(0, 0, 2, KC_X);
    KeymapKey  key_i(0, 0, 3, KC_I);
    set_keymap({key_z, key_x, key_i});

    EXPECT_NO_REPORT(driver);
    tap_combo({key_z, key_x});
    VERIFY_AND_CLEAR(driver);

    EXPECT_REPORT(driver, (KC_I, KC_LEFT_SHIFT));
    EXPECT_EMPTY_REPORT(driver);
    tap_key(key_i);
    VERIFY_AND_CLEAR(driver);
}

TEST_F(Combo, combo_single_key_twice) {
    TestDriver driver;
    KeymapKey  key_a(0, 0, 1, KC_A);
    set_keymap({key_a});

    EXPECT_REPORT(driver, (KC_B));
    tap_combo({key_a});
    VERIFY_AND_CLEAR(driver);

    EXPECT_REPORT(driver, (KC_B));
    EXPECT_EMPTY_REPORT(driver);
    tap_combo({key_a});
    VERIFY_AND_CLEAR(driver);
}

TEST_F(Combo, longer_overlap_wins_then_shorter_is_available) {
    TestDriver driver;
    InSequence in_sequence;
    KeymapKey  d(0, 0, 1, KC_D);
    KeymapKey  e(0, 0, 2, KC_E);
    KeymapKey  f(0, 0, 3, KC_F);
    set_keymap({d, e, f});

    EXPECT_REPORT(driver, (KC_L));
    EXPECT_EMPTY_REPORT(driver);
    tap_combo({d, e, f});

    EXPECT_REPORT(driver, (KC_S));
    EXPECT_EMPTY_REPORT(driver);
    tap_combo({d, e});
}

TEST_F(Combo, replacing_members_uses_the_new_chord_only) {
    TestDriver driver;
    InSequence in_sequence;
    KeymapKey  g(0, 0, 1, KC_G);
    KeymapKey  h(0, 0, 2, KC_H);
    KeymapKey  j(0, 0, 3, KC_J);
    set_keymap({g, h, j});

    EXPECT_REPORT(driver, (KC_R));
    EXPECT_EMPTY_REPORT(driver);
    tap_combo({g, h});

    remap_combo(true);
    EXPECT_REPORT(driver, (KC_G));
    EXPECT_REPORT(driver, (KC_G, KC_H));
    EXPECT_REPORT(driver, (KC_H));
    EXPECT_EMPTY_REPORT(driver);
    tap_combo({g, h});

    EXPECT_REPORT(driver, (KC_R));
    EXPECT_EMPTY_REPORT(driver);
    tap_combo({g, j});
    remap_combo(false);
}

TEST_F(Combo, disabling_keeps_active_combo_until_chord_releases) {
    TestDriver driver;
    KeymapKey  d(0, 0, 1, KC_D);
    KeymapKey  e(0, 0, 2, KC_E);
    set_keymap({d, e});

    EXPECT_REPORT(driver, (KC_S));
    d.press();
    run_one_scan_loop();
    e.press();
    idle_for(COMBO_TERM + 2);
    VERIFY_AND_CLEAR(driver);

    EXPECT_NO_REPORT(driver);
    combo_disable();
    e.release();
    run_one_scan_loop();
    VERIFY_AND_CLEAR(driver);

    EXPECT_EMPTY_REPORT(driver);
    d.release();
    run_one_scan_loop();
    combo_enable();
}
