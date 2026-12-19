/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#ifndef Q20PM_SLEEP_H
#define Q20PM_SLEEP_H

#include <q20pm/lpr.h>
#include <q20pm/solver.h>

#include <stdbool.h>
#include <stdint.h>

/*
 * The sleep decision loop, ported from sleep_perform_lpm 0x1ae60
 * (src/os/qnx/sleep_os.c).  It queries the platform for the wakeup
 * deadlines, calls the solver with a single-mode budget, then enters the
 * chosen modes and exits them in reverse, recording the outcome in a
 * per-core history ring.
 *
 * The QNX NPA queries and the WFI callout are abstracted in
 * q20pm_sleep_ops; the Android platform layer implements them.
 */
struct q20pm_sleep_ops {
	q20pm_tick_t (*timetick)(void);
	/* NPA queries on the wakeup node: ids 4096 and 4097. */
	uint32_t (*query_wakeup)(unsigned int query_id);
	/* NPA query 4099 (minimum duration), core 0 only. */
	uint32_t (*query_min_duration)(void);
	/* NPA query 4096 on /sleep/lpr, field [2]: the registry handle. */
	uint32_t (*query_lpr_latency)(void);
	bool (*interrupt_pending)(void);
	/* sleep_target_swfi: WFI with the shutdown flags (1, 0). */
	void (*swfi)(void);
	void (*log)(int level, const char *message);
};

#define Q20PM_SLEEP_HISTORY 100

struct q20pm_sleep {
	const struct q20pm_sleep_ops *ops;
	struct q20pm_registry *registry;

	struct q20pm_solver_output output;
	struct q20pm_mode *mode_storage[1];

	/* dword_4A23C[core], [core + 2], [core + 211], [core + 213]. */
	uint32_t state_a[Q20PM_CORES];
	uint32_t state_b[Q20PM_CORES];
	bool in_sleep[Q20PM_CORES];
	uint32_t counter[Q20PM_CORES];

	/* History ring at unk_4A258, 100 words per core. */
	uint32_t history[Q20PM_CORES][Q20PM_SLEEP_HISTORY];
	uint32_t history_count[Q20PM_CORES];

	/* dword_4A24C: sleep enabled. */
	bool enabled;
};

void q20pm_sleep_init(struct q20pm_sleep *sleep,
		      const struct q20pm_sleep_ops *ops,
		      struct q20pm_registry *registry);

/*
 * One sleep attempt: min_duration is the caller's cap in sclk ticks,
 * duration_ms the planned sleep in milliseconds.
 */
void q20pm_sleep_perform_lpm(struct q20pm_sleep *sleep, uint32_t min_duration,
			    uint32_t duration_ms);

/* History bits recorded by q20pm_sleep_perform_lpm. */
#define Q20PM_SLEEP_ENTERED 0x1u
#define Q20PM_SLEEP_SHORT_SWFI 0x4u
#define Q20PM_SLEEP_MODES 0x8u
#define Q20PM_SLEEP_MODES_DONE 0x10u
#define Q20PM_SLEEP_EARLY_WAKEUP 0x80000000u

#endif /* Q20PM_SLEEP_H */
