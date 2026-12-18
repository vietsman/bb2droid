/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/bb10_modes.h>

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

/* LPRs referenced by the recipes whose descriptors live in the memory
 * region the provider could not read (0x4fa00-0x50b00) or that are not
 * defined on this build. */
static const char *const expected_unresolved[] = {
	"cpu_vdd0.power_collapse",
	"cpu_vdd0.power_collapse_rpmhs",
	"cpu_vdd1.power_collapse_rpmhs",
	"pxo.shutdown",
	"vdd_dig_svs.svs_min_level",
	"vdd_dig_svs.svs_nom_level",
};
static bool expected_seen[sizeof(expected_unresolved) / sizeof(expected_unresolved[0])];

static bool mode_exists(const char *lpr, size_t lpr_len, const char *mode)
{
	size_t i;

	for (i = 0; i < bb10_mode_count; i++) {
		const struct bb10_mode_record *m = &bb10_modes[i];

		if (strncmp(m->lpr, lpr, lpr_len) == 0 && m->lpr[lpr_len] == '\0' &&
		    strcmp(m->name, mode) == 0)
			return true;
	}
	return false;
}

static void check_recipe(const struct bb10_synth_recipe *recipe)
{
	char buf[512];
	char *p;
	unsigned int components = 0;

	snprintf(buf, sizeof(buf), "%s", recipe->name);
	p = buf;
	while (*p != '\0') {
		char *end = strchr(p, '+');
		char *start = p;
		char *dot;

		if (end != NULL)
			*end = '\0';
		while (*start == ' ')
			start++;
		{
			char *tail = start + strlen(start);
			while (tail > start && tail[-1] == ' ')
				*--tail = '\0';
		}
		if (*start != '\0') {
			components++;
			dot = strchr(start, '.');
			CHECK(dot != NULL);
			if (dot != NULL) {
				*dot = '\0';
				if (!mode_exists(start, strlen(start), dot + 1)) {
					size_t i;
					bool known = false;

					for (i = 0; i < sizeof(expected_unresolved) / sizeof(expected_unresolved[0]); i++) {
						char full[128];

						snprintf(full, sizeof(full), "%s.%s", start, dot + 1);
						if (strcmp(expected_unresolved[i], full) == 0) {
							expected_seen[i] = true;
							known = true;
							break;
						}
					}
					if (!known) {
						fprintf(stderr, "unexpected unresolved mode: %s.%s\n", start, dot + 1);
						failures++;
					}
				}
				*dot = '.';
			}
		}
		if (end == NULL)
			break;
		p = end + 1;
	}
	CHECK(components == recipe->component_count);
}

int main(void)
{
	size_t i;

	/* Every LPR declares as many modes as the table holds.  The synth
	 * LPRs are virtual: their modes are the recipes. */
	for (i = 0; i < bb10_lpr_count; i++) {
		const struct bb10_lpr_record *lpr = &bb10_lprs[i];
		size_t j;
		unsigned int found = 0;

		if (strncmp(lpr->name, "synth", 5) == 0)
			continue;
		for (j = 0; j < bb10_mode_count; j++)
			if (strcmp(bb10_modes[j].lpr, lpr->name) == 0)
				found++;
		CHECK(found == lpr->mode_count);
	}
	CHECK(bb10_synth_recipe_count ==
	      bb10_lprs[10].mode_count + bb10_lprs[11].mode_count);

	/* Every recipe names as many components as it declares, and every
	 * component resolves except the documented ones. */
	for (i = 0; i < bb10_synth_recipe_count; i++)
		check_recipe(&bb10_synth_recipes[i]);
	for (i = 0; i < sizeof(expected_unresolved) / sizeof(expected_unresolved[0]); i++)
		CHECK(expected_seen[i]);

	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return EXIT_FAILURE;
	}
	printf("modes_test: all checks passed\n");
	return EXIT_SUCCESS;
}
