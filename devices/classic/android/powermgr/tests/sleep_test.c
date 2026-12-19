/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/sleep.h>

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

static q20pm_tick_t fake_tick;
static uint32_t recorded_x;
static bool ints_pending;
static unsigned int swfi_calls;
static unsigned int log_lines;
static char trace[16];
static size_t trace_len;

static q20pm_tick_t tick(void) { return fake_tick += 10; }
static uint32_t wakeup(unsigned int id) { return id == 4096 ? 3000 : 2000; }
static uint32_t min_duration(void) { return 5000; }
static uint32_t lpr_latency(void) { return 0; }
static bool pending(void) { return ints_pending; }
static void swfi(void) { swfi_calls++; }
static void log_line(int level, const char *message) { (void)level; (void)message; log_lines++; }

static const struct q20pm_sleep_ops sleep_ops = {
	.timetick = tick,
	.query_wakeup = wakeup,
	.query_min_duration = min_duration,
	.query_lpr_latency = lpr_latency,
	.interrupt_pending = pending,
	.swfi = swfi,
	.log = log_line,
};

static uint32_t record_x(const void *coeffs, uint32_t x)
{
	(void)coeffs;
	recorded_x = x;
	return 10;
}

static void inner_enter(q20pm_tick_t duration)
{
	(void)duration;
	if (trace_len + 1 < sizeof(trace))
		trace[trace_len++] = 'I';
}

static void inner_exit(void)
{
	if (trace_len + 1 < sizeof(trace))
		trace[trace_len++] = 'i';
}

static struct q20pm_mode inner = {
	.name = "inner",
	.enter = inner_enter,
	.exit = inner_exit,
	.refcount = 1,
	.power = { .tag = 0, .constant = 100 },
	.enter_latency = { .coeffs = &recorded_x, .tag = 2, .fn = record_x },
	.exit_latency = { .tag = 1, .constant = 5 },
};

static const struct q20pm_mode *outer_components[] = { &inner };
static struct q20pm_mode *outer_stack[1];
static struct q20pm_mode outer = {
	.name = "outer",
	.components = outer_components,
	.component_count = 1,
	.entered = outer_stack,
};

static struct q20pm_mode *lpr_modes[] = { &outer };
static struct q20pm_lpr lpr = {
	.name = "test", .core_mask = 3, .modes = lpr_modes, .mode_count = 1,
};
static struct q20pm_lpr *registry_lprs[] = { &lpr };
static struct q20pm_registry registry = {
	.lprs = registry_lprs, .lpr_count = 1,
};

int main(void)
{
	static struct q20pm_sleep sleep;

	q20pm_set_current_core(0);
	lpr.registry = &registry;
	inner.parent = &lpr;
	q20pm_sleep_init(&sleep, &sleep_ops, &registry);

	/* A normal sleep: solver runs, modes enter and exit. */
	ints_pending = false;
	trace_len = 0;
	q20pm_sleep_perform_lpm(&sleep, 10000, 1000);
	CHECK(sleep.history[0][0] == (Q20PM_SLEEP_ENTERED | Q20PM_SLEEP_MODES | Q20PM_SLEEP_MODES_DONE));
	CHECK(trace_len == 2 && trace[0] == 'I' && trace[1] == 'i');
	CHECK(recorded_x == 2000);
	CHECK(sleep.counter[0] == 1);
	CHECK(swfi_calls == 0);

	/* A pending interrupt wakes early and records it. */
	ints_pending = true;
	trace_len = 0;
	q20pm_sleep_perform_lpm(&sleep, 10000, 1000);
	CHECK(sleep.history[0][1] == (Q20PM_SLEEP_ENTERED | Q20PM_SLEEP_EARLY_WAKEUP));
	CHECK(trace_len == 0);

	/* Too little time: the SWFI path. */
	ints_pending = false;
	trace_len = 0;
	q20pm_sleep_perform_lpm(&sleep, 5, 1000);
	CHECK(sleep.history[0][2] == (Q20PM_SLEEP_ENTERED | Q20PM_SLEEP_SHORT_SWFI));
	CHECK(swfi_calls == 1);
	CHECK(trace_len == 0);
	CHECK(sleep.counter[0] == 2);

	/* A core already in sleep does nothing. */
	sleep.in_sleep[0] = true;
	q20pm_sleep_perform_lpm(&sleep, 10000, 1000);
	CHECK(sleep.history[0][3] == 0);
	sleep.in_sleep[0] = false;

	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return EXIT_FAILURE;
	}
	printf("sleep_test: all checks passed\n");
	return EXIT_SUCCESS;
}
