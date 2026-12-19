/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/lpr.h>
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

/* A sleep cycle: solve, enter every chosen mode with the shrinking
 * duration, then exit them in reverse. */

static char trace[64];
static size_t trace_len;
static q20pm_tick_t durations[8];
static size_t duration_count;
static q20pm_tick_t fake_tick;

static q20pm_tick_t tick_fn(void)
{
	return fake_tick += 10;
}

static void trace_add(char c)
{
	if (trace_len + 1 < sizeof(trace))
		trace[trace_len++] = c;
}

static void record_enter(q20pm_tick_t duration, char c)
{
	trace_add(c);
	if (duration_count < 8)
		durations[duration_count++] = duration;
}

static void enter_a(q20pm_tick_t d) { record_enter(d, 'A'); }
static void exit_a(void) { trace_add('a'); }
static void enter_b(q20pm_tick_t d) { record_enter(d, 'B'); }
static void exit_b(void) { trace_add('b'); }
static void enter_c(q20pm_tick_t d) { record_enter(d, 'C'); }
static void exit_c(void) { trace_add('c'); }

static struct q20pm_mode ca = {
	.name = "a", .enter = enter_a, .exit = exit_a, .refcount = 1,
	.power = { .tag = 0, .constant = 200 },
};
static struct q20pm_mode cb = {
	.name = "b", .enter = enter_b, .exit = exit_b, .refcount = 1,
	.power = { .tag = 0, .constant = 100 },
};
static struct q20pm_mode cc = {
	.name = "c", .enter = enter_c, .exit = exit_c, .refcount = 1,
	.power = { .tag = 0, .constant = 50 },
};

static const struct q20pm_mode *deep_components[] = { &ca, &cb };
static struct q20pm_mode *deep_stack[2];
static struct q20pm_mode deep = {
	.name = "deep",
	.components = deep_components,
	.component_count = 2,
	.entered = deep_stack,
	.enter_latency = { .tag = 1, .constant = 20 },
	.exit_latency = { .tag = 1, .constant = 10 },
};

static const struct q20pm_mode *light_components[] = { &cc };
static struct q20pm_mode *light_stack[1];
static struct q20pm_mode light = {
	.name = "light",
	.components = light_components,
	.component_count = 1,
	.entered = light_stack,
	.enter_latency = { .tag = 1, .constant = 5 },
	.exit_latency = { .tag = 1, .constant = 5 },
};

static struct q20pm_mode *lpr_deep_modes[] = { &deep };
static struct q20pm_mode *lpr_light_modes[] = { &light };
static struct q20pm_lpr lpr_deep = {
	.name = "deep_lpr", .core_mask = 3, .modes = lpr_deep_modes, .mode_count = 1,
};
static struct q20pm_lpr lpr_light = {
	.name = "light_lpr", .core_mask = 3, .modes = lpr_light_modes, .mode_count = 1,
};
static struct q20pm_lpr *cycle_lprs[] = { &lpr_deep, &lpr_light };
static struct q20pm_registry cycle_registry = {
	.lprs = cycle_lprs, .lpr_count = 2,
};

int main(void)
{
	struct q20pm_mode *chosen[4];
	struct q20pm_solver_output out = { .modes = chosen };
	struct q20pm_solver_input in = {
		.latency_budget = 1000,
		.hard_duration = 1000,
		.soft_duration = 1000,
		.registry = &cycle_registry,
		.max_modes = 4,
	};
	q20pm_tick_t remaining = 1000;
	size_t i;

	q20pm_set_current_core(0);
	q20pm_set_timetick(tick_fn);

	q20pm_solve_legacy(&in, &out);
	CHECK(out.count == 2);
	CHECK(out.modes[0] == &deep);
	CHECK(out.modes[1] == &light);
	CHECK(out.backoff == 0);

	/* BB10 flow: enter every mode of the set, reverse it, then iterate
	 * it again to exit. */
	q20pm_modes_enter_and_reverse(out.modes, out.count, remaining);
	for (i = 0; i < out.count; i++)
		q20pm_mode_exit(out.modes[i]);

	trace[trace_len] = '\0';
	CHECK(strcmp(trace, "ABCcba") == 0);
	/* Every action saw less than the full duration, and inside the
	 * two-component mode each one less than the previous. */
	CHECK(duration_count == 3);
	CHECK(durations[0] < 1000);
	CHECK(durations[1] < durations[0]);
	CHECK(durations[2] < 1000);

	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return EXIT_FAILURE;
	}
	printf("cycle_test: all checks passed\n");
	return EXIT_SUCCESS;
}
