/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/bb10_build.h>

#include <stdio.h>
#include <string.h>

static uint32_t unported_calls;

uint32_t q20pm_bb10_unported_calls(void)
{
	return unported_calls;
}

static uint32_t unported_stub(const void *coeffs, uint32_t x)
{
	(void)coeffs;
	(void)x;
	unported_calls++;
	return 1;
}

static struct q20pm_provider port_provider(const struct q20pm_provider *source)
{
	struct q20pm_provider provider = *source;

	if (provider.tag == 2 || provider.tag == 3)
		provider.fn = unported_stub;
	return provider;
}

static uint32_t flags_of(const struct bb10_mode_record *record)
{
	uint32_t flags = Q20PM_LAT_ALL_CONSTANT;

	if (record->enter.tag != 1)
		flags &= ~Q20PM_LAT_ENTER_CONSTANT;
	if (record->exit.tag != 1)
		flags &= ~Q20PM_LAT_EXIT_CONSTANT;
	return flags;
}

static struct q20pm_lpr *lpr_named(struct q20pm_bb10 *bb, const char *name)
{
	size_t i;

	for (i = 0; i < bb->registry.lpr_count; i++)
		if (strcmp(bb->registry.lprs[i]->name, name) == 0)
			return bb->registry.lprs[i];
	return NULL;
}

struct q20pm_mode *q20pm_bb10_find(struct q20pm_bb10 *bb, const char *lpr,
				  const char *mode)
{
	struct q20pm_lpr *owner = lpr_named(bb, lpr);
	size_t i;

	if (owner == NULL)
		return NULL;
	for (i = 0; i < owner->mode_count; i++)
		if (strcmp(owner->modes[i]->name, mode) == 0)
			return owner->modes[i];
	return NULL;
}

static struct q20pm_mode *add_mode(struct q20pm_bb10 *bb, struct q20pm_lpr *lpr)
{
	struct q20pm_mode *mode;

	if (bb->mode_count >= Q20PM_BB10_MAX_MODES)
		return NULL;
	if (lpr->mode_count >= Q20PM_BB10_MAX_COMPONENTS)
		return NULL;
	mode = &bb->modes[bb->mode_count++];
	memset(mode, 0, sizeof(*mode));
	mode->parent = lpr;
	lpr->modes[lpr->mode_count++] = mode;
	return mode;
}

/* Split a recipe into dotted component names and attach the resolved modes
 * to the container. */
static void build_recipe(struct q20pm_bb10 *bb, const struct bb10_synth_recipe *recipe)
{
	struct q20pm_mode *container = &bb->recipes[bb->recipe_count];
	struct q20pm_mode **stack = bb->recipe_components[bb->recipe_count];
	size_t count = 0;
	char buf[512];
	char *p;

	if (bb->recipe_count >= Q20PM_BB10_MAX_RECIPES)
		return;
	snprintf(buf, sizeof(buf), "%s", recipe->name);
	memset(container, 0, sizeof(*container));
	container->name = recipe->name;
	container->latency_flags = Q20PM_LAT_ALL_CONSTANT;
	p = buf;
	while (*p != '\0' && count < Q20PM_BB10_MAX_COMPONENTS) {
		char *end = strchr(p, '+');
		char *start = p;
		char *dot;
		char *tail;

		if (end != NULL)
			*end = '\0';
		while (*start == ' ')
			start++;
		tail = start + strlen(start);
		while (tail > start && tail[-1] == ' ')
			*--tail = '\0';
		dot = strchr(start, '.');
		if (*start != '\0' && dot != NULL) {
			struct q20pm_mode *mode;

			*dot = '\0';
			mode = q20pm_bb10_find(bb, start, dot + 1);
			*dot = '.';
			if (mode != NULL) {
				stack[count++] = mode;
				container->latency_flags &= mode->latency_flags;
			}
		}
		if (end == NULL)
			break;
		p = end + 1;
	}
	container->components = (const struct q20pm_mode *const *)stack;
	container->component_count = count;
	bb->recipe_count++;
}

/* Recipes are listed in memory order: the synth_core0 entries first, then
 * the single synth_core1 entry.  The recorded mode counts split them. */
static void attach_recipe(struct q20pm_bb10 *bb, struct q20pm_mode *container,
			  size_t recipe_index)
{
	size_t core1_start = bb10_synth_recipe_count - bb10_lprs[11].mode_count;
	struct q20pm_lpr *owner =
		lpr_named(bb, recipe_index < core1_start ? "synth_core0" : "synth_core1");

	if (owner != NULL && owner->mode_count < Q20PM_BB10_MAX_COMPONENTS)
		owner->modes[owner->mode_count++] = container;
}

void q20pm_bb10_init(struct q20pm_bb10 *bb)
{
	size_t i;

	memset(bb, 0, sizeof(*bb));
	unported_calls = 0;

	bb->registry.lprs = bb->lpr_ptrs;
	for (i = 0; i < bb10_lpr_count; i++) {
		struct q20pm_lpr *lpr = &bb->lprs[i];

		lpr->name = bb10_lprs[i].name;
		lpr->core_mask = bb10_lprs[i].core_mask;
		lpr->registry = &bb->registry;
		lpr->modes = bb->lpr_modes[i];
		lpr->mode_count = 0;
		bb->lpr_ptrs[i] = lpr;
		bb->registry.lpr_count++;
	}

	for (i = 0; i < bb10_mode_count; i++) {
		const struct bb10_mode_record *record = &bb10_modes[i];
		struct q20pm_lpr *lpr = lpr_named(bb, record->lpr);
		struct q20pm_mode *mode;

		if (lpr == NULL)
			continue;
		mode = add_mode(bb, lpr);
		if (mode == NULL)
			continue;
		mode->name = record->name;
		mode->enter_latency = port_provider(&record->enter);
		mode->exit_latency = port_provider(&record->exit);
		mode->power = port_provider(&record->power);
		/* Power uses another encoding: any nonzero tag is a call. */
		if (mode->power.tag != 0)
			mode->power.fn = unported_stub;
		mode->backoff_selector = record->backoff_selector;
		if (record->backoff_selector != 0) {
			mode->backoff.coeffs =
				(const void *)(uintptr_t)record->backoff_selector;
			mode->backoff.tag = record->backoff_field_a;
			mode->backoff.fn =
				(uint32_t (*)(const void *, uint32_t))(uintptr_t)
					record->backoff_field_b;
		} else {
			mode->backoff = mode->exit_latency;
		}
		mode->latency_flags = flags_of(record);
		mode->flags = record->flags;
		mode->lock_id = record->lock_id;
	}

	for (i = 0; i < bb10_synth_recipe_count; i++) {
		size_t before = bb->recipe_count;

		build_recipe(bb, &bb10_synth_recipes[i]);
		if (bb->recipe_count != before)
			attach_recipe(bb, &bb->recipes[before], i);
	}
}
