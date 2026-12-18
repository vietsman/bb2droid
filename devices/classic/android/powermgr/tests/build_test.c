/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/bb10_build.h>
#include <q20pm/solver.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                          \
	do {                                                                  \
		if (!(cond)) {                                                  \
			fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__,   \
				__LINE__, #cond);                                 \
			failures++;                                             \
		}                                                             \
	} while (0)

int main(void)
{
	static struct q20pm_bb10 bb;
	struct q20pm_mode *chosen[16];
	struct q20pm_solver_output out = { .modes = chosen };
	struct q20pm_solver_input in = {
		.latency_budget = 10000,
		.hard_duration = 10000,
		.soft_duration = 10000,
		.max_modes = 16,
	};

	q20pm_set_current_core(0);
	q20pm_bb10_init(&bb);
	in.registry = &bb.registry;

	/* The whole extracted inventory is instantiated. */
	CHECK(bb.registry.lpr_count == 13);
	CHECK(bb.mode_count == 21);
	CHECK(bb.recipe_count == 16);
	CHECK(q20pm_bb10_find(&bb, "rpm", "handshake") != NULL);
	CHECK(q20pm_bb10_find(&bb, "swfi_core0", "l2cache_power_collapse") != NULL);
	CHECK(q20pm_bb10_find(&bb, "pxo", "shutdown") == NULL);

	/* The cheapest mode of core 0 is afab_min_level, enter 1 + exit 1. */
	q20pm_registry_update_min_latency(&bb.registry, &bb.lprs[0]);
	CHECK(bb.registry.min_mode[0] == q20pm_bb10_find(&bb, "afab", "afab_min_level"));
	CHECK(q20pm_registry_min_enabled_latency(&bb.registry, 0, 0) == 2);

	/* The 11-component recipe sums the latencies of the modes that exist:
	 * enter 0xe7, exit 0x179 (two of its names, pxo and cpu_vdd0, are not
	 * in the readable image). */
	CHECK(q20pm_mode_enter_latency(&bb.recipes[0], 0, 0) == 0xe7);
	CHECK(q20pm_mode_exit_latency(&bb.recipes[0], 0, 0) == 0x179);

	/*
	 * Only modes with a power saving are chosen.  In the real table the
	 * mpm, rpm, rpm_batch, spm and swfi power_collapse modes score 0, so
	 * the solver keeps the first positive-power mode of each eligible
	 * LPR: afab, l2_cache, swfi_core0, synth_core0 (first recipe) and
	 * vdd_dig.
	 */
	q20pm_solve_legacy(&in, &out);
	CHECK(out.count == 5);
	CHECK(strcmp(out.modes[0]->name, "afab_min_level") == 0);
	CHECK(strcmp(out.modes[1]->name, "no_retention") == 0);
	CHECK(strcmp(out.modes[2]->name, "clk_gate_with_ramp") == 0);
	CHECK(out.modes[3] == &bb.recipes[0]);
	CHECK(strcmp(out.modes[4]->name, "min_level_0") == 0);
	CHECK(q20pm_bb10_unported_calls() > 0);

	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return EXIT_FAILURE;
	}
	printf("build_test: all checks passed\n");
	return EXIT_SUCCESS;
}
