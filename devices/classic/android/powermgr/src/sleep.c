/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/sleep.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void log_message(struct q20pm_sleep *sleep, const char *message)
{
	if (sleep->ops->log != NULL)
		sleep->ops->log(4, message);
}

void q20pm_sleep_init(struct q20pm_sleep *sleep,
		      const struct q20pm_sleep_ops *ops,
		      struct q20pm_registry *registry)
{
	memset(sleep, 0, sizeof(*sleep));
	sleep->ops = ops;
	sleep->registry = registry;
	sleep->output.modes = sleep->mode_storage;
	sleep->allowed[0] = true;
	sleep->allowed[1] = true;
	sleep->solve = q20pm_solve_legacy;
}

void q20pm_sleep_allowed_set(struct q20pm_sleep *sleep, unsigned int core,
			     bool allowed)
{
	if (core < Q20PM_CORES)
		sleep->allowed[core] = allowed;
}

bool q20pm_sleep_allowed_is_set(struct q20pm_sleep *sleep, unsigned int core)
{
	return core < Q20PM_CORES ? sleep->allowed[core] : false;
}

int32_t q20pm_sleep_get_latency_budget(struct q20pm_sleep *sleep,
				      unsigned int core)
{
	int32_t value;

	if (core >= Q20PM_CORES || sleep->ops->query_latency_budget == NULL)
		return -1;
	value = sleep->ops->query_latency_budget(core);
	return value == 0 ? -1 : value;
}

void q20pm_sleep_solver_set(struct q20pm_sleep *sleep,
			    const struct q20pm_solver_handle *handle)
{
	if (sleep->solver_handle != NULL && sleep->solver_handle->destroy != NULL)
		sleep->solver_handle->destroy();
	sleep->solver_handle = handle;
	if (handle != NULL) {
		if (handle->init != NULL)
			handle->init();
		sleep->solve = handle->solve != NULL ? handle->solve
						    : q20pm_solve_legacy;
	} else {
		sleep->solve = q20pm_solve_legacy;
	}
}

void q20pm_sleep_perform_lpm(struct q20pm_sleep *sleep, uint32_t min_duration,
			    uint32_t duration_ms)
{
	const struct q20pm_sleep_ops *ops = sleep->ops;
	unsigned int core = q20pm_current_core();
	uint32_t index;
	uint32_t duration_ticks;
	q20pm_tick_t entered_at;
	q20pm_tick_t expected_end;
	uint32_t soft;
	uint32_t hard;
	uint32_t budget;
	uint32_t wakeup_min;
	uint32_t latency;
	uint32_t min_ticks;
	uint32_t level;
	uint32_t mode_latency;
	size_t i;

	if (core >= Q20PM_CORES) {
		fprintf(stderr, "q20pm: sleep on an unknown core\n");
		abort();
	}
	if (!sleep->allowed[core])
		return;
	if (sleep->in_sleep[core])
		return;

	index = sleep->history_count[core] % Q20PM_SLEEP_HISTORY;
	sleep->history_count[core]++;
	sleep->history[core][index] = Q20PM_SLEEP_ENTERED;
	duration_ticks = (duration_ms << 15) / 1000;
	entered_at = ops->timetick();
	log_message(sleep, "Sleep entry");

	/* Query order follows the binary: 4096, 4097, then 4099 on core 0. */
	soft = ops->query_wakeup(4096);
	hard = ops->query_wakeup(4097);
	wakeup_min = core == 0 ? ops->query_min_duration() : 0xffffffffu;
	budget = wakeup_min;
	if (budget > duration_ticks)
		budget = duration_ticks;
	if (hard > min_duration)
		hard = min_duration;
	expected_end = ops->timetick();
	latency = ops->query_lpr_latency();
	(void)latency;
	sleep->state_a[core] = 7;
	sleep->state_b[core] = 2;
	min_ticks = hard < soft ? hard : soft;

	if (ops->interrupt_pending() || min_ticks == 0) {
		log_message(sleep, "Early wakeup");
		sleep->history[core][index] |= Q20PM_SLEEP_EARLY_WAKEUP;
		log_message(sleep, "Sleep exit");
		return;
	}

	level = sleep->counter[core] + 1;
	sleep->counter[core] = level;
	if (level == 0) {
		sleep->counter[core] = 1;
		level = 1;
	}

	mode_latency = q20pm_registry_min_enabled_latency(sleep->registry,
							 min_ticks, level);
	if (min_ticks > sleep->state_a[core] + sleep->state_b[core] + mode_latency &&
	    min_ticks > sleep->state_a[core] + 10 &&
	    budget > mode_latency + sleep->state_b[core]) {
		struct q20pm_solver_input in = {
			.latency_budget = budget,
			.hard_duration = hard,
			.soft_duration = soft,
			.registry = sleep->registry,
			.max_modes = 1,
			.level = level,
		};

		sleep->solve(&in, &sleep->output);
		sleep->history[core][index] |= Q20PM_SLEEP_MODES;
		if (sleep->output.count != 0) {
			if (!ops->interrupt_pending()) {
				q20pm_tick_t woke;

				log_message(sleep, "Entering modes");
				for (i = 0; i < sleep->output.count; i++)
					q20pm_mode_enter(sleep->output.modes[i],
							 min_ticks);
				log_message(sleep, "Exiting modes");
				for (i = sleep->output.count; i-- > 0;)
					q20pm_mode_exit(sleep->output.modes[i]);
				sleep->history[core][index] |=
					Q20PM_SLEEP_MODES_DONE;
				woke = ops->timetick();
				if (woke - entered_at >
				    expected_end + hard - entered_at)
					log_message(sleep, "Late Wakeup");
				log_message(sleep, "Sleep exit");
			} else {
				log_message(sleep, "Early wakeup");
				sleep->history[core][index] |=
					Q20PM_SLEEP_EARLY_WAKEUP;
				log_message(sleep, "Sleep exit");
			}
		} else {
			log_message(sleep, "Short SWFI");
			sleep->history[core][index] |= Q20PM_SLEEP_SHORT_SWFI;
			ops->swfi();
			log_message(sleep, "Sleep exit");
		}
	} else {
		log_message(sleep, "Short SWFI");
		sleep->history[core][index] |= Q20PM_SLEEP_SHORT_SWFI;
		ops->swfi();
		log_message(sleep, "Sleep exit");
	}
}
