// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "qp.h"

painter_font_handle_t linear_load_font(const void *buffer);
bool linear_close_font(painter_font_handle_t font);
bool linear_lookup(painter_font_handle_t font, uint32_t code, uint8_t *width, int32_t *position);
