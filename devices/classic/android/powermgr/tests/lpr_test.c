/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/lpr.h>

#include <stdio.h>
#include <stdlib.h>

static int failures;

#define CHECK(cond)                                                          \
	do {                                                                  \
		if (!(cond)) {                                                  \
			fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__,   \
				__LINE__, #cond);                                 \
			failures++;                                             \
		}                                                             \
	} while (0)

static uint32_t calls;

static uint32_t polynomial(const void *coeffs, uint32_t x)
{
	calls++;
	return *(const uint32_t *)coeffs * x + 5;
}

static struct q20pm_mode leaf_a = {
	.name = "leaf_a",
	.enter_latency = { .tag = 1, .constant = 100 },
	.exit_latency = { .tag = 1, .constant = 50 },
	.latency_flags = Q20PM_LAT_ALL_CONSTANT,
};

static struct q20pm_mode leaf_b = {
	.name = "leaf_b",
	.enter_latency = { .tag = 1, .constant = 30 },
	.exit_latency = { .tag = 1, .constant = 10 },
	.latency_flags = Q20PM_LAT_ALL_CONSTANT,
};

static const struct q20pm_mode *container_components[] = { &leaf_a, &leaf_b };

static struct q20pm_mode container = {
	.name = "container",
	.components = container_components,
	.component_count = 2,
	.latency_flags = Q20PM_LAT_ALL_CONSTANT,
};

static uint32_t scale = 7;

static struct q20pm_latency_cache leaf_c_cache;
static struct q20pm_mode leaf_c = {
	.name = "leaf_c",
	.enter_latency = { .coeffs = &scale, .tag = 2, .fn = polynomial },
	.exit_latency = { .tag = 1, .constant = 0 },
	.latency_flags = Q20PM_LAT_EXIT_CONSTANT | Q20PM_LAT_BACKOFF_CONSTANT,
	.cache = &leaf_c_cache,
	.enter = (void (*)(q20pm_tick_t))0,
};

/* leaf_c has no enter action, so its power is the constant in coeffs. */
static struct q20pm_mode power_constant = {
	.name = "power_constant",
	.power = { .coeffs = (const void *)42u },
};

static const struct q20pm_mode *power_components[] = { &power_constant };

static struct q20pm_mode power_container = {
	.name = "power_container",
	.components = power_components,
	.component_count = 1,
};

static struct q20pm_mode *lpr_a_modes[] = { &leaf_a };
static struct q20pm_mode *lpr_b_modes[] = { &leaf_b };
static struct q20pm_mode *lpr_c_modes[] = { &leaf_c };

static struct q20pm_lpr lpr_a = {
	.name = "a", .core_mask = 3, .modes = lpr_a_modes, .mode_count = 1,
};
static struct q20pm_lpr lpr_b = {
	.name = "b", .core_mask = 3, .modes = lpr_b_modes, .mode_count = 1,
};
static struct q20pm_lpr lpr_c = {
	.name = "c", .core_mask = 1, .modes = lpr_c_modes, .mode_count = 1,
};

static struct q20pm_lpr *registry_lprs[] = { &lpr_a, &lpr_b, NULL };
static struct q20pm_registry registry = {
	.lprs = registry_lprs,
	.lpr_count = 2,
};

int main(void)
{
	q20pm_set_current_core(0);

	/* Leaf latencies are the provider values. */
	CHECK(q20pm_mode_enter_latency(&leaf_a, 0, 0) == 100);
	CHECK(q20pm_mode_exit_latency(&leaf_a, 0, 0) == 50);

	/* A container sums over its components. */
	CHECK(q20pm_mode_enter_latency(&container, 0, 0) == 130);
	CHECK(q20pm_mode_exit_latency(&container, 0, 0) == 60);

	/* The registry caches the cheapest mode of a core. */
	q20pm_registry_update_min_latency(&registry, &lpr_a);
	CHECK(registry.min_mode[0] == &leaf_b);
	CHECK(q20pm_registry_min_enabled_latency(&registry, 0, 0) == 40);

	/* A mode with components has dynamic latencies: the cache drops. */
	registry_lprs[2] = &lpr_c;
	registry.lpr_count = 3;
	q20pm_registry_update_min_latency(&registry, &lpr_a);
	CHECK(registry.min_mode[0] == NULL);
	CHECK(q20pm_registry_min_enabled_latency(&registry, 0, 0) == 5);

	/* With a level, a provider result is reused per core. */
	calls = 0;
	CHECK(q20pm_mode_enter_latency(&container, 0, 0) == 130);
	(void)leaf_c;
	struct q20pm_mode *c_parent_components[1] = { &leaf_c };
	struct q20pm_mode c_parent = {
		.name = "c_parent",
		.components = (const struct q20pm_mode *const *)c_parent_components,
		.component_count = 1,
	};
	CHECK(q20pm_mode_enter_latency(&c_parent, 4, 5) == 33);
	CHECK(calls == 1);
	CHECK(q20pm_mode_enter_latency(&c_parent, 4, 5) == 33);
	CHECK(calls == 1);
	q20pm_set_current_core(1);
	CHECK(q20pm_mode_enter_latency(&c_parent, 4, 5) == 33);
	CHECK(calls == 2);
	q20pm_set_current_core(0);
	CHECK(q20pm_mode_enter_latency(&c_parent, 4, 0) == 33);
	CHECK(calls == 3);
	CHECK(q20pm_mode_enter_latency(&c_parent, 4, 0) == 33);
	CHECK(calls == 4);

	/* Power: a component without an enter action is constant. */
	CHECK(q20pm_mode_power(&power_container, 0, 0) == 42);

	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return EXIT_FAILURE;
	}
	printf("lpr_test: all checks passed\n");
	return EXIT_SUCCESS;
}
