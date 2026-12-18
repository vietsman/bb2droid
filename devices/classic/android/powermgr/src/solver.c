/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/solver.h>

/*
 * sleep_legacy_solver_fcn 0x292f0.  Per enabled LPR, choose the mode with
 * the highest power saving among those that fit the latency budget and
 * the remaining duration, then charge its latencies to the budgets and
 * add its backoff time.
 */
void q20pm_solve_legacy(const struct q20pm_solver_input *input,
			struct q20pm_solver_output *output)
{
	uint32_t budget = input->latency_budget;
	uint32_t hard = input->hard_duration;
	uint32_t soft = input->soft_duration;
	struct q20pm_registry *registry = input->registry;
	unsigned int core = q20pm_current_core();
	size_t count = 0;
	uint32_t backoff = 0;
	size_t li;

	output->count = 0;
	output->backoff = 0;
	for (li = 0; li < registry->lpr_count; li++) {
		struct q20pm_lpr *lpr = registry->lprs[li];
		struct q20pm_mode *best = NULL;
		uint32_t best_power = 0;
		uint32_t best_enter = 0;
		uint32_t best_exit = 0;
		uint32_t duration;
		size_t mi;

		if ((lpr->core_mask & (1u << core)) == 0)
			continue;
		duration = hard <= soft ? hard : soft;
		for (mi = 0; mi < lpr->mode_count; mi++) {
			struct q20pm_mode *mode = lpr->modes[mi];
			uint32_t enter = q20pm_mode_enter_latency(mode, duration,
								 input->level);
			uint32_t exit = q20pm_mode_exit_latency(mode, duration,
							       input->level);
			uint32_t power = (uint32_t)q20pm_mode_power(mode, duration,
								   input->level);

			if (budget < enter + exit || duration < enter + exit)
				continue;
			if (best_power < power) {
				best = mode;
				best_power = power;
				best_enter = enter;
				best_exit = exit;
			}
		}
		if (best != NULL && count < input->max_modes) {
			output->modes[count++] = best;
			backoff += q20pm_mode_backoff(best, duration, input->level);
			budget -= best_enter + best_exit;
			hard -= best_enter + best_exit;
			soft -= best_enter;
		}
	}
	output->count = count;
	output->backoff = backoff;
}
