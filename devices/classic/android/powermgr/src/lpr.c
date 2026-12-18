/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/lpr.h>

#include <stdio.h>
#include <stdlib.h>

static unsigned int current_core;

unsigned int q20pm_current_core(void)
{
	return current_core;
}

void q20pm_set_current_core(unsigned int core)
{
	current_core = core;
}

static void fail(const char *what)
{
	fprintf(stderr, "q20pm: %s\n", what);
	abort();
}

/*
 * A latency or power value.  A provider with tag 0 carries the value in
 * coeffs, otherwise fn computes it from coeffs and x.
 */
static q20pm_tick_t provider_value(const struct q20pm_provider *provider,
				   uint32_t x)
{
	if (provider->tag == 0)
		return (q20pm_tick_t)(uintptr_t)provider->coeffs;
	if (provider->fn == NULL)
		fail("provider without function");
	return provider->fn(provider->coeffs, x);
}

enum cache_slot { SLOT_ENTER, SLOT_EXIT, SLOT_POWER };

/*
 * One component's contribution to a container's total.  Mirrors the
 * cache protocol shared by CLprm_getEnterLatency (cache slots level[core]
 * and enter[core]), CLprm_getExitLatency (exit[core]) and CLprm_getPower
 * (power[core]): a result is reused only when a level was supplied and
 * matches the cached one.
 */
static q20pm_tick_t component_value(struct q20pm_mode *component,
				    const struct q20pm_provider *provider,
				    uint32_t x, uint32_t level,
				    enum cache_slot slot)
{
	struct q20pm_latency_cache *cache = component->cache;
	unsigned int core = q20pm_current_core();
	q20pm_tick_t value;

	if (cache != NULL && level != 0 && cache->level[core] == level) {
		switch (slot) {
		case SLOT_ENTER:
			return cache->enter[core];
		case SLOT_EXIT:
			return cache->exit[core];
		case SLOT_POWER:
			return cache->power[core];
		}
	}
	value = provider_value(provider, x);
	if (cache != NULL && level != 0) {
		cache->level[core] = level;
		switch (slot) {
		case SLOT_ENTER:
			cache->enter[core] = value;
			break;
		case SLOT_EXIT:
			cache->exit[core] = value;
			break;
		case SLOT_POWER:
			cache->power[core] = value;
			break;
		}
	}
	return value;
}

bool q20pm_mode_has_constant_latencies(const struct q20pm_mode *mode)
{
	/* CLprm_hasConstantLatencies 0x282b8: a mode without components has
	 * constant latencies. */
	return mode->component_count == 0;
}

q20pm_tick_t q20pm_mode_enter_latency(struct q20pm_mode *mode, uint32_t x,
				     uint32_t level)
{
	q20pm_tick_t sum = 0;
	size_t i;

	if (mode == NULL)
		fail("enter latency of a null mode");
	if (q20pm_current_core() >= Q20PM_CORES)
		fail("enter latency on an unknown core");
	if (q20pm_mode_has_constant_latencies(mode))
		return provider_value(&mode->enter_latency, x);
	for (i = 0; i < mode->component_count; i++)
		sum += component_value((struct q20pm_mode *)mode->components[i],
				       &mode->components[i]->enter_latency, x,
				       level, SLOT_ENTER);
	return sum;
}

q20pm_tick_t q20pm_mode_exit_latency(struct q20pm_mode *mode, uint32_t x,
				    uint32_t level)
{
	q20pm_tick_t sum = 0;
	size_t i;

	if (mode == NULL)
		fail("exit latency of a null mode");
	if (q20pm_current_core() >= Q20PM_CORES)
		fail("exit latency on an unknown core");
	if (q20pm_mode_has_constant_latencies(mode))
		return provider_value(&mode->exit_latency, x);
	for (i = 0; i < mode->component_count; i++)
		sum += component_value((struct q20pm_mode *)mode->components[i],
				       &mode->components[i]->exit_latency, x,
				       level, SLOT_EXIT);
	return sum;
}

int32_t q20pm_mode_power(struct q20pm_mode *mode, uint32_t x, uint32_t level)
{
	int32_t sum = 0;
	size_t i;

	if (mode == NULL)
		fail("power of a null mode");
	if (q20pm_current_core() >= Q20PM_CORES)
		fail("power on an unknown core");
	for (i = 0; i < mode->component_count; i++) {
		struct q20pm_mode *component = (struct q20pm_mode *)mode->components[i];

		/*
		 * CLprm_getPower guards the power provider on the enter
		 * action at mode+0x30: without one, the provider carries a
		 * constant power in coeffs, otherwise it is evaluated.
		 */
		if (component->enter == NULL)
			sum += (int32_t)(uintptr_t)component->power.coeffs;
		else
			sum += (int32_t)component_value(component, &component->power,
						       x, level, SLOT_POWER);
	}
	return sum;
}

static bool lpr_on_core(const struct q20pm_lpr *lpr, unsigned int core)
{
	return (lpr->core_mask & (1u << core)) != 0;
}

void q20pm_registry_update_min_latency(struct q20pm_registry *registry,
				       struct q20pm_lpr *lpr)
{
	unsigned int saved_core = q20pm_current_core();
	unsigned int core;

	if (lpr == NULL)
		fail("update of a null LPR");
	for (core = 0; core < Q20PM_CORES; core++) {
		struct q20pm_mode *best = NULL;
		uint32_t best_latency = 0xffffffff;
		size_t li;

		if (!lpr_on_core(lpr, core))
			continue;
		q20pm_set_current_core(core);
		for (li = 0; li < registry->lpr_count; li++) {
			struct q20pm_lpr *other = registry->lprs[li];
			size_t mi;

			if (!lpr_on_core(other, core))
				continue;
			for (mi = 0; mi < other->mode_count; mi++) {
				struct q20pm_mode *mode = other->modes[mi];
				uint32_t latency;

				if (!q20pm_mode_has_constant_latencies(mode)) {
					best = NULL;
					goto store;
				}
				latency = q20pm_mode_exit_latency(mode, 0, 0) +
					  q20pm_mode_enter_latency(mode, 0, 0);
				if (latency < best_latency) {
					best = mode;
					best_latency = latency;
				}
			}
		}
store:
		registry->min_mode[core] = best;
	}
	q20pm_set_current_core(saved_core);
}

uint32_t q20pm_registry_min_enabled_latency(struct q20pm_registry *registry,
					   uint32_t x, uint32_t level)
{
	unsigned int core = q20pm_current_core();
	struct q20pm_mode *cached;
	uint32_t min = 0;
	bool found = false;
	size_t li;

	if (core >= Q20PM_CORES)
		fail("minimum latency on an unknown core");
	cached = registry->min_mode[core];
	if (cached != NULL)
		return q20pm_mode_enter_latency(cached, x, level) +
		       q20pm_mode_exit_latency(cached, x, level);
	for (li = 0; li < registry->lpr_count; li++) {
		struct q20pm_lpr *lpr = registry->lprs[li];
		size_t mi;

		if (!lpr_on_core(lpr, core))
			continue;
		found = true;
		if (!min)
			min = 0xffffffff;
		for (mi = 0; mi < lpr->mode_count; mi++) {
			struct q20pm_mode *mode = lpr->modes[mi];
			uint32_t latency = q20pm_mode_enter_latency(mode, x, level) +
					   q20pm_mode_exit_latency(mode, x, level);

			if (latency <= min)
				min = latency;
		}
	}
	(void)found;
	return min;
}
