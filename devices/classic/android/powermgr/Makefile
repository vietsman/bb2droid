# SPDX-License-Identifier: Apache-2.0
# Copyright The bb2droid Authors
CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O2 -Iinclude
BUILD := build

TESTS := $(BUILD)/lpr_test $(BUILD)/engine_test $(BUILD)/cycle_test $(BUILD)/modes_test $(BUILD)/spm_test $(BUILD)/build_test $(BUILD)/mpmint_test $(BUILD)/actions_test $(BUILD)/rpm_test $(BUILD)/sleep_test $(BUILD)/platform_test $(BUILD)/rpm_sleep_test

all: $(TESTS) $(BUILD)/q20pmd

$(BUILD)/lpr_test: src/lpr.c tests/lpr_test.c include/q20pm/lpr.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ src/lpr.c tests/lpr_test.c

$(BUILD)/engine_test: src/lpr.c src/solver.c tests/engine_test.c include/q20pm/lpr.h include/q20pm/solver.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ src/lpr.c src/solver.c tests/engine_test.c

$(BUILD)/cycle_test: src/lpr.c src/solver.c tests/cycle_test.c include/q20pm/lpr.h include/q20pm/solver.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ src/lpr.c src/solver.c tests/cycle_test.c

$(BUILD)/modes_test: src/bb10_modes.c tests/modes_test.c include/q20pm/lpr.h include/q20pm/bb10_modes.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ src/bb10_modes.c tests/modes_test.c

$(BUILD)/spm_test: src/hal_spm.c tests/spm_test.c include/q20pm/hal_spm.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ src/hal_spm.c tests/spm_test.c

$(BUILD)/build_test: src/lpr.c src/solver.c src/bb10_modes.c src/bb10_build.c src/actions.c tests/build_test.c include/q20pm/lpr.h include/q20pm/solver.h include/q20pm/bb10_modes.h include/q20pm/bb10_build.h include/q20pm/actions.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ src/lpr.c src/solver.c src/bb10_modes.c src/bb10_build.c src/actions.c tests/build_test.c

$(BUILD)/mpmint_test: src/hal_mpmint.c tests/mpmint_test.c include/q20pm/hal_mpmint.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ src/hal_mpmint.c tests/mpmint_test.c

$(BUILD)/actions_test: src/actions.c src/lpr.c tests/actions_test.c include/q20pm/actions.h include/q20pm/lpr.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ src/actions.c src/lpr.c tests/actions_test.c

$(BUILD)/rpm_test: src/rpm_resources.c src/rpm_wire.c tests/rpm_test.c include/q20pm/rpm.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ src/rpm_resources.c src/rpm_wire.c tests/rpm_test.c

$(BUILD)/sleep_test: src/sleep.c src/solver.c src/lpr.c tests/sleep_test.c include/q20pm/sleep.h include/q20pm/solver.h include/q20pm/lpr.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ src/sleep.c src/solver.c src/lpr.c tests/sleep_test.c

$(BUILD)/platform_test: src/platform_android.c tests/platform_test.c include/q20pm/platform.h include/q20pm/lpr.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ src/platform_android.c tests/platform_test.c

$(BUILD)/rpm_sleep_test: src/rpm_sleep.c src/rpm_resources.c tests/rpm_sleep_test.c include/q20pm/rpm_sleep.h include/q20pm/rpm.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ src/rpm_sleep.c src/rpm_resources.c tests/rpm_sleep_test.c

$(BUILD)/q20pmd: src/q20pmd.c src/sleep.c src/solver.c src/lpr.c src/bb10_modes.c src/bb10_build.c src/actions.c src/hal_spm.c src/platform_android.c $(wildcard include/q20pm/*.h)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -o $@ src/q20pmd.c src/sleep.c src/solver.c src/lpr.c src/bb10_modes.c src/bb10_build.c src/actions.c src/hal_spm.c src/platform_android.c

test: $(TESTS)
	./$(BUILD)/lpr_test
	./$(BUILD)/engine_test
	./$(BUILD)/cycle_test
	./$(BUILD)/modes_test
	./$(BUILD)/spm_test
	./$(BUILD)/build_test
	./$(BUILD)/mpmint_test
	./$(BUILD)/actions_test
	./$(BUILD)/rpm_test
	./$(BUILD)/sleep_test
	./$(BUILD)/platform_test
	./$(BUILD)/rpm_sleep_test

clean:
	rm -rf $(BUILD)

.PHONY: all test clean
