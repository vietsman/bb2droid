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

/* Enter/exit ordering. */
static char trace[64];
static size_t trace_len;

static void trace_add(char c)
{
	if (trace_len + 1 < sizeof(trace))
		trace[trace_len++] = c;
}

static void trace_reset(void)
{
	trace_len = 0;
	trace[0] = '\0';
}

static void trace_expect(const char *expected)
{
	size_t len = strlen(expected);

	if (trace_len != len || memcmp(trace, expected, len) != 0) {
		fprintf(stderr, "trace: got \"%.*s\", want \"%s\"\n",
			(int)trace_len, trace, expected);
		failures++;
	}
	trace_reset();
}

static void enter_a(q20pm_tick_t duration) { (void)duration; trace_add('A'); }
static void exit_a(void) { trace_add('a'); }
static void enter_b(q20pm_tick_t duration) { (void)duration; trace_add('B'); }
static void exit_b(void) { trace_add('b'); }

static struct q20pm_mode mode_a = {
	.name = "a", .enter = enter_a, .exit = exit_a, .refcount = 1,
};
static struct q20pm_mode mode_b = {
	.name = "b", .enter = enter_b, .exit = exit_b, .refcount = 1,
};
static const struct q20pm_mode *pair[] = { &mode_a, &mode_b };
static struct q20pm_mode pair_mode = {
	.name = "pair", .components = pair, .component_count = 2,
};
static struct q20pm_mode *pair_stack[2];

/* Solver modes. */
static uint32_t last_x;
static uint32_t record_x(const void *coeffs, uint32_t x)
{
	(void)coeffs;
	last_x = x;
	return 10;
}

static struct q20pm_mode m1 = {
	.name = "m1",
	.enter_latency = { .tag = 1, .constant = 10 },
	.exit_latency = { .tag = 1, .constant = 5 },
	.power = { .tag = 1, .constant = 100 },
	.latency_flags = Q20PM_LAT_ALL_CONSTANT,
};
static struct q20pm_mode m2 = {
	.name = "m2",
	.enter_latency = { .coeffs = &last_x, .tag = 2, .fn = record_x },
	.exit_latency = { .tag = 1, .constant = 10 },
	.power = { .tag = 1, .constant = 300 },
	.latency_flags = Q20PM_LAT_EXIT_CONSTANT | Q20PM_LAT_BACKOFF_CONSTANT,
	.backoff_selector = 1,
	.backoff = { .tag = 1, .constant = 77 },
};
static struct q20pm_mode m3 = {
	.name = "m3",
	.enter_latency = { .tag = 1, .constant = 5 },
	.exit_latency = { .tag = 1, .constant = 5 },
	.power = { .tag = 1, .constant = 50 },
	.latency_flags = Q20PM_LAT_ALL_CONSTANT,
};

static struct q20pm_mode *lpr1_modes[] = { &m1, &m2 };
static struct q20pm_mode *lpr2_modes[] = { &m3 };
static struct q20pm_lpr lpr1 = {
	.name = "lpr1", .core_mask = 3, .modes = lpr1_modes, .mode_count = 2,
};
static struct q20pm_lpr lpr2 = {
	.name = "lpr2", .core_mask = 3, .modes = lpr2_modes, .mode_count = 1,
};
static struct q20pm_lpr *solver_lprs[] = { &lpr1, &lpr2 };
static struct q20pm_registry solver_registry = {
	.lprs = solver_lprs, .lpr_count = 2,
};

static struct q20pm_mode *chosen[4];

static void run_solver(uint32_t budget, uint32_t hard, uint32_t soft,
		       struct q20pm_solver_output *out)
{
	struct q20pm_solver_input in = {
		.latency_budget = budget,
		.hard_duration = hard,
		.soft_duration = soft,
		.registry = &solver_registry,
		.max_modes = 4,
	};

	memset(out, 0, sizeof(*out));
	out->modes = chosen;
	q20pm_solve_legacy(&in, out);
}

int main(void)
{
	struct q20pm_solver_output out;

	q20pm_set_current_core(0);
	pair_mode.entered = pair_stack;

	/* Outermost enter runs the actions in order, exit runs them in
	 * reverse. */
	trace_reset();
	q20pm_mode_enter(&pair_mode, 100);
	q20pm_mode_exit(&pair_mode);
	trace_expect("ABba");

	/* With the refcount above one, the same pair is neither entered
	 * nor exited. */
	mode_a.refcount = 2;
	mode_b.refcount = 2;
	q20pm_mode_enter(&pair_mode, 100);
	q20pm_mode_exit(&pair_mode);
	trace_expect("");

	/* Q20PM_MODE_ALWAYS runs the action on every enter and exit,
	 * whatever the refcount. */
	mode_a.flags = Q20PM_MODE_ALWAYS;
	mode_b.flags = Q20PM_MODE_ALWAYS;
	q20pm_mode_enter(&pair_mode, 100);
	q20pm_mode_exit(&pair_mode);
	trace_expect("ABba");

	/* Solver: the highest power mode wins when everything fits. */
	run_solver(1000, 1000, 1000, &out);
	CHECK(out.count == 2);
	CHECK(out.modes[0] == &m2);
	CHECK(out.modes[1] == &m3);
	CHECK(out.backoff == 77);
	CHECK(last_x == 1000);

	/* A tight budget keeps only what fits: at 18, m1 (15) fits and
	 * m2 (20) does not, leaving no budget for m3 (10). */
	run_solver(18, 1000, 1000, &out);
	CHECK(out.count == 1);
	CHECK(out.modes[0] == &m1);

	/* At 30, m2 (20) wins on power and m3 (10) still fits after it. */
	run_solver(30, 1000, 1000, &out);
	CHECK(out.count == 2);
	CHECK(out.modes[0] == &m2);
	CHECK(out.modes[1] == &m3);

	/* Too tight for anything. */
	run_solver(9, 1000, 1000, &out);
	CHECK(out.count == 0);

	/* The duration handed to the providers is the smaller of hard and
	 * soft. */
	run_solver(1000, 100, 50, &out);
	CHECK(last_x == 50);

	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return EXIT_FAILURE;
	}
	printf("engine_test: all checks passed\n");
	return EXIT_SUCCESS;
}
