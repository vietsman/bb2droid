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

static q20pm_tick_t (*timetick_fn)(void);
static void (*lock_fn)(uint32_t lock_id);
static void (*unlock_fn)(uint32_t lock_id);
static void (*log_fn)(int level, const char *message);

static q20pm_tick_t default_timetick(void)
{
	static q20pm_tick_t tick;

	return tick++;
}

q20pm_tick_t q20pm_timetick(void)
{
	return timetick_fn != NULL ? timetick_fn() : default_timetick();
}

void q20pm_set_timetick(q20pm_tick_t (*fn)(void))
{
	timetick_fn = fn;
}

void q20pm_lock(uint32_t lock_id)
{
	if (lock_fn != NULL)
		lock_fn(lock_id);
}

void q20pm_unlock(uint32_t lock_id)
{
	if (unlock_fn != NULL)
		unlock_fn(lock_id);
}

void q20pm_set_lock_hooks(void (*lock)(uint32_t), void (*unlock)(uint32_t))
{
	lock_fn = lock;
	unlock_fn = unlock;
}

void q20pm_set_log_hook(void (*fn)(int level, const char *message))
{
	log_fn = fn;
}

static void log_mode(int level, const char *event,
		     const struct q20pm_mode *mode)
{
	char message[160];

	if (log_fn == NULL)
		return;
	snprintf(message, sizeof(message), "%s (lprm: \"%s\")", event,
		 mode->name != NULL ? mode->name : "?");
	log_fn(level, message);
}

static void fail(const char *what)
{
	fprintf(stderr, "q20pm: %s\n", what);
	abort();
}

/*
 * A latency or power value.  A provider with tag 1 carries the value in
 * the function slot, tags 2 and 3 call fn(coeffs, x), anything else is
 * zero - the exact rules of CLprm_getLPRMLatency 0x27a74.
 */
static q20pm_tick_t provider_value(const struct q20pm_provider *provider,
				   uint32_t x)
{
	switch (provider->tag) {
	case 1:
		return provider->constant;
	case 2:
	case 3:
		if (provider->fn == NULL)
			fail("provider without function");
		return provider->fn(provider->coeffs, x);
	default:
		return 0;
	}
}

/*
 * Power values use another encoding than latencies (CLprm_getPower
 * 0x27e48): tag 0 carries the constant in the function slot, anything
 * else calls fn(coeffs, x).
 */
static int32_t power_value(const struct q20pm_provider *provider, uint32_t x)
{
	if (provider->tag == 0)
		return (int32_t)provider->constant;
	if (provider->fn == NULL)
		fail("power provider without function");
	return (int32_t)provider->fn(provider->coeffs, x);
}

enum cache_slot { SLOT_ENTER, SLOT_EXIT, SLOT_BACKOFF, SLOT_POWER };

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
		case SLOT_BACKOFF:
			return cache->backoff[core];
		case SLOT_POWER:
			return cache->power[core];
		}
	}
	value = slot == SLOT_POWER ? (q20pm_tick_t)power_value(provider, x)
				   : provider_value(provider, x);
	if (cache != NULL && level != 0) {
		cache->level[core] = level;
		switch (slot) {
		case SLOT_ENTER:
			cache->enter[core] = value;
			break;
		case SLOT_EXIT:
			cache->exit[core] = value;
			break;
		case SLOT_BACKOFF:
			cache->backoff[core] = value;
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
	/* CLprm_hasConstantLatencies 0x282b8: enter and exit are constant. */
	return (mode->latency_flags &
		(Q20PM_LAT_ENTER_CONSTANT | Q20PM_LAT_EXIT_CONSTANT)) ==
	       (Q20PM_LAT_ENTER_CONSTANT | Q20PM_LAT_EXIT_CONSTANT);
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
	if (mode->component_count == 0)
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
	if (mode->component_count == 0)
		return provider_value(&mode->exit_latency, x);
	for (i = 0; i < mode->component_count; i++)
		sum += component_value((struct q20pm_mode *)mode->components[i],
				       &mode->components[i]->exit_latency, x,
				       level, SLOT_EXIT);
	return sum;
}

/*
 * CLprm_getBackOffTime 0x27d10: the time the AP will need after the wake
 * interrupt before it can run again.  Per component, backoff_selector
 * chooses between the exit provider and the backoff provider.
 */
q20pm_tick_t q20pm_mode_backoff(struct q20pm_mode *mode, uint32_t x,
			       uint32_t level)
{
	q20pm_tick_t sum = 0;
	size_t i;

	if (mode == NULL)
		fail("backoff of a null mode");
	if (q20pm_current_core() >= Q20PM_CORES)
		fail("backoff on an unknown core");
	if (mode->component_count == 0)
		return provider_value(&mode->backoff, x);
	for (i = 0; i < mode->component_count; i++) {
		struct q20pm_mode *component = (struct q20pm_mode *)mode->components[i];
		const struct q20pm_provider *provider;

		provider = component->backoff_selector == 0
				   ? &component->exit_latency
				   : &component->backoff;
		sum += component_value(component, provider, x, level, SLOT_BACKOFF);
	}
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
	/*
	 * CLprm_getPower 0x27e48 sums the power of the component list.  A
	 * leaf's list holds the mode itself (CLprm_init adds the synth
	 * descriptor as its first component), so its provider value is
	 * returned here directly - the same result as the binary's sum.
	 */
	if (mode->component_count == 0)
		return power_value(&mode->power, x);
	for (i = 0; i < mode->component_count; i++) {
		struct q20pm_mode *component = (struct q20pm_mode *)mode->components[i];

		sum += (int32_t)component_value(component, &component->power, x,
					       level, SLOT_POWER);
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

/*
 * CLprm_enter 0x27f68.  Walk the components in order, record each on the
 * entered stack, and run its enter action when it is the outermost entry
 * (refcount reaches zero) or when the mode is flagged Q20PM_MODE_ALWAYS.
 * The duration handed to each action is the sleep duration reduced by
 * the time the previous actions took.
 */
void q20pm_mode_enter(struct q20pm_mode *mode, q20pm_tick_t duration)
{
	q20pm_tick_t start = q20pm_timetick();
	size_t i;

	if (mode == NULL)
		fail("enter of a null mode");
	if (mode->entered == NULL && mode->component_count > 0)
		fail("enter without a bookkeeping stack");
	mode->duration = duration;
	for (i = 0; i < mode->component_count; i++) {
		struct q20pm_mode *component = (struct q20pm_mode *)mode->components[i];
		uint32_t flags = component->flags;
		uint32_t parent_counter = component->parent != NULL
						  ? component->parent->counter
						  : 0;
		bool always = (flags & Q20PM_MODE_ALWAYS) != 0;
		bool no_lock = (flags & Q20PM_MODE_NO_LOCK) != 0;

		mode->entered[i] = component;
		mode->entered_count = i + 1;
		if (always || --component->refcount == 0) {
			if (!no_lock)
				q20pm_lock(component->lock_id);
			if (!always || ((parent_counter - 1) & parent_counter) == 0) {
				component->enter_count++;
				component->last_enter = q20pm_timetick();
			}
			{
				q20pm_tick_t elapsed =
					q20pm_timetick() - start;
				uint32_t remaining = mode->duration;

				if (remaining < elapsed) {
					log_mode(2, "Adjust duration skipped",
						 component);
				} else {
					uint32_t next = remaining - elapsed;

					mode->duration = next;
					if (remaining < next)
						fail("duration overflow");
				}
			}
			start = q20pm_timetick();
			log_mode(3, "Mode entering", component);
			if (component->enter != NULL)
				component->enter(mode->duration);
			if (!no_lock)
				q20pm_unlock(component->lock_id);
		}
	}
}

/*
 * CLprm_exit 0x280dc.  Walk the entered stack in reverse, run each exit
 * action when the refcount returns to one (or always), and clear the
 * stack entries.  The count itself is the mode count and is not reset,
 * exactly as in the binary; cleared entries are skipped.
 */
void q20pm_mode_exit(struct q20pm_mode *mode)
{
	int i;

	if (mode == NULL)
		fail("exit of a null mode");
	for (i = (int)mode->entered_count - 1; i >= 0; i--) {
		struct q20pm_mode *component = mode->entered[i];
		uint32_t flags;
		uint32_t parent_counter;
		bool always;
		bool no_lock;

		if (component == NULL)
			continue;
		flags = component->flags;
		parent_counter = component->parent != NULL
					  ? component->parent->counter
					  : 0;
		always = (flags & Q20PM_MODE_ALWAYS) != 0;
		no_lock = (flags & Q20PM_MODE_NO_LOCK) != 0;
		log_mode(4, "Mode exiting", component);
		if (always || ++component->refcount == 1) {
			if (!no_lock)
				q20pm_lock(component->lock_id);
			if (component->exit != NULL)
				component->exit();
			if (((parent_counter - 1) & parent_counter) == 0 || !always)
				component->last_enter =
					q20pm_timetick() - component->last_enter;
			if (!no_lock)
				q20pm_unlock(component->lock_id);
		}
		mode->entered[i] = NULL;
	}
}

/*
 * sleep_modes_enter_and_reverse 0x1a47a: enter every mode of the set,
 * then reverse the set in place (the binary swaps the list's next links
 * and its head/tail at +8/+12).
 */
void q20pm_modes_enter_and_reverse(struct q20pm_mode **modes, size_t count,
				   q20pm_tick_t duration)
{
	size_t i;

	for (i = 0; i < count; i++)
		q20pm_mode_enter(modes[i], duration);
	for (i = 0; i < count / 2; i++) {
		struct q20pm_mode *swap = modes[i];

		modes[i] = modes[count - 1 - i];
		modes[count - 1 - i] = swap;
	}
}
