# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O2 -Iinclude
BUILD := build

all: $(BUILD)/lpr_test

$(BUILD)/lpr_test: src/lpr.c tests/lpr_test.c include/q20pm/lpr.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ src/lpr.c tests/lpr_test.c

test: $(BUILD)/lpr_test
	./$(BUILD)/lpr_test

clean:
	rm -rf $(BUILD)

.PHONY: all test clean
