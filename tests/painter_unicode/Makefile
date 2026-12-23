# SPDX-License-Identifier: GPL-2.0-or-later
# Run with make -C tests/painter_unicode [test|bench].
.DEFAULT_GOAL := test

ROOT := ../..
PAINTER := $(ROOT)/quantum/painter
BUILD_DIR ?= $(ROOT)/.build/painter_unicode
LINEAR_SOURCE ?= $(PAINTER)/qp_draw_text.c
SOURCES := test.c linear.c $(addprefix $(PAINTER)/,qff.c qgf.c qp_draw_codec.c qp_stream.c)
HEADERS := quantum.h linear.h $(wildcard $(PAINTER)/*.h)
INCLUDES := -I. -I$(PAINTER) -I$(ROOT)/quantum -I$(ROOT)/quantum/unicode
LINEAR_DEFINE := -DQP_LINEAR_SOURCE='"$(abspath $(LINEAR_SOURCE))"'
CFLAGS += -std=gnu11 -O3 -ffunction-sections -fdata-sections
# Omit display rendering code and its hardware dependencies from the host executable.
ifeq ($(shell uname -s),Darwin)
LDFLAGS += -Wl,-dead_strip
else
LDFLAGS += -Wl,--gc-sections
endif

.PHONY: test bench
test: $(BUILD_DIR)/flash $(BUILD_DIR)/ram
	$(BUILD_DIR)/flash
	$(BUILD_DIR)/ram

bench: $(BUILD_DIR)/flash
	$(BUILD_DIR)/flash --bench

$(BUILD_DIR)/flash: $(SOURCES) $(HEADERS) $(PAINTER)/qp_draw_text.c $(LINEAR_SOURCE) Makefile
	mkdir -p $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(INCLUDES) $(CFLAGS) $(LINEAR_DEFINE) $(SOURCES) $(LDFLAGS) -o $@

$(BUILD_DIR)/ram: $(SOURCES) $(HEADERS) $(PAINTER)/qp_draw_text.c $(LINEAR_SOURCE) Makefile
	mkdir -p $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(INCLUDES) $(CFLAGS) $(LINEAR_DEFINE) -DQUANTUM_PAINTER_LOAD_FONTS_TO_RAM=1 $(SOURCES) $(LDFLAGS) -o $@
