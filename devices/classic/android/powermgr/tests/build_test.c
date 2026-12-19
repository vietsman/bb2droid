/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/actions.h>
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

static unsigned int put_calls;
static unsigned int last_resource;
static unsigned int tsens_disable_calls;
static unsigned int tsens_enable_calls;
static unsigned int shutdown_calls;
static unsigned int last_cpu;
static unsigned int last_mode;

static void mock_put(uint32_t resource, uint32_t size, const void *data)
{
	(void)size;
	(void)data;
	put_calls++;
	last_resource = resource;
}
static void mock_noop(void) {}
static void mock_trigger(uint32_t relative) { (void)relative; }
static void mock_lpm(uint32_t lpm, uint32_t core) { (void)lpm; (void)core; }
static void mock_spm(uint32_t core, uint32_t enable) { (void)core; (void)enable; }
static void mock_bypass(uint32_t core, uint32_t mode) { (void)core; (void)mode; }
static void mock_apps(uint32_t cpu, uint32_t mode)
{
	shutdown_calls++;
	last_cpu = cpu;
	last_mode = mode;
}
static void mock_tsens_disable(void) { tsens_disable_calls++; }
static void mock_tsens_enable(void) { tsens_enable_calls++; }
static q20pm_tick_t mock_tick(void) { return 0; }

static const struct q20pm_action_ops mock_ops = {
	.rpmsleep_begin = mock_noop,
	.rpmsleep_put_sleep = mock_put,
	.rpmsleep_end = mock_noop,
	.rpmsleep_set_timed_trigger = mock_trigger,
	.spm_set_low_power_mode = mock_lpm,
	.spm_enable = mock_spm,
	.spm_set_rpm_bypass = mock_bypass,
	.apps_shutdown = mock_apps,
	.tsens_disable = mock_tsens_disable,
	.tsens_enable = mock_tsens_enable,
	.timetick = mock_tick,
};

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

	/* Binding: the extracted vdd_dig.min_level_0 mode now runs the
	 * ported action, which votes three RPM resources and stops TSENS. */
	{
		uint32_t deadline[2] = { 0, 0 };
		struct q20pm_actions actions;
		struct q20pm_mode *vdd;
		struct q20pm_mode *swfi;

		q20pm_actions_init(&actions, &mock_ops, deadline);
		q20pm_bb10_bind_actions(&bb, &actions);

		vdd = q20pm_bb10_find(&bb, "vdd_dig", "min_level_0");
		CHECK(vdd != NULL && vdd->enter != NULL && vdd->exit != NULL);
		if (vdd != NULL && vdd->enter != NULL) {
			put_calls = 0;
			tsens_disable_calls = 0;
			tsens_enable_calls = 0;
			vdd->enter(1000);
			CHECK(put_calls == 3);
			CHECK(last_resource == 30);
			CHECK(tsens_disable_calls == 1);
			vdd->exit();
			CHECK(tsens_enable_calls == 1);
		}

		swfi = q20pm_bb10_find(&bb, "swfi_core0", "clk_gate_with_ramp");
		CHECK(swfi != NULL && swfi->enter != NULL);
		if (swfi != NULL && swfi->enter != NULL) {
			shutdown_calls = 0;
			swfi->enter(1000);
			CHECK(shutdown_calls == 1);
			CHECK(last_cpu == 1);
			CHECK(last_mode == 1);
		}

		/* Empty BB10 actions stay empty. */
		CHECK(q20pm_bb10_find(&bb, "mpm_warmup", "fast_warmup")->enter == NULL);
	}

	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return EXIT_FAILURE;
	}
	printf("build_test: all checks passed\n");
	return EXIT_SUCCESS;
}
