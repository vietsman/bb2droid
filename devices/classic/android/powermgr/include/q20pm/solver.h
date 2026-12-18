/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#ifndef Q20PM_SOLVER_H
#define Q20PM_SOLVER_H

#include <q20pm/lpr.h>

/*
 * The legacy sleep solver (sleep_legacy_solver_fcn 0x292f0).
 *
 * For every LPR enabled on the current core it walks the modes and picks
 * the one with the highest power saving that fits both the latency budget
 * and the remaining duration.  Each selection consumes its enter+exit
 * latency from the budget and the hard duration, its enter latency from
 * the soft duration, and adds its backoff time to the total.
 */

struct q20pm_solver_input {
	uint32_t latency_budget;      /* [0] */
	uint32_t hard_duration;        /* [1] */
	uint32_t soft_duration;        /* [2] */
	struct q20pm_registry *registry; /* [3] */
	size_t max_modes;             /* [4] */
	uint32_t level;               /* [5] */
};

struct q20pm_solver_output {
	struct q20pm_mode **modes;     /* [0] */
	size_t count;                 /* [1] */
	uint32_t backoff;             /* [2] */
};

void q20pm_solve_legacy(const struct q20pm_solver_input *input,
			struct q20pm_solver_output *output);

#endif /* Q20PM_SOLVER_H */
