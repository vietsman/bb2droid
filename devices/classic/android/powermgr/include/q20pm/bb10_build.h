/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#ifndef Q20PM_BB10_BUILD_H
#define Q20PM_BB10_BUILD_H

#include <q20pm/bb10_modes.h>
#include <q20pm/lpr.h>

struct q20pm_actions;

/*
 * Instantiate the extracted BB10 inventory as engine objects: one
 * q20pm_lpr per bb10_lpr_record, one q20pm_mode per bb10_mode_record,
 * and one container per composite recipe whose components are resolved
 * from the recipe string.
 *
 * BB10 action and polynomial addresses are not ported yet.  Providers
 * with tag 2 or 3 are wired to a counting stub so the tables can run on
 * the host; q20pm_bb10_unported_calls reports how often it was reached.
 */

#define Q20PM_BB10_MAX_MODES 64
#define Q20PM_BB10_MAX_LPRS 16
#define Q20PM_BB10_MAX_COMPONENTS 16
#define Q20PM_BB10_MAX_RECIPES 16

struct q20pm_bb10 {
	struct q20pm_mode modes[Q20PM_BB10_MAX_MODES];
	size_t mode_count;

	struct q20pm_mode *lpr_modes[Q20PM_BB10_MAX_LPRS][Q20PM_BB10_MAX_COMPONENTS];
	struct q20pm_lpr lprs[Q20PM_BB10_MAX_LPRS];
	struct q20pm_lpr *lpr_ptrs[Q20PM_BB10_MAX_LPRS];
	struct q20pm_registry registry;

	struct q20pm_mode recipes[Q20PM_BB10_MAX_RECIPES];
	struct q20pm_mode *recipe_components[Q20PM_BB10_MAX_RECIPES][Q20PM_BB10_MAX_COMPONENTS];
	size_t recipe_count;
};

void q20pm_bb10_init(struct q20pm_bb10 *bb);

/*
 * Attach the ported action functions to the instantiated modes, matching
 * the BB10 action addresses recorded in the mode table.  Modes whose BB10
 * action is empty keep a NULL action, like the nullsubs they come from.
 */
void q20pm_bb10_bind_actions(struct q20pm_bb10 *bb, struct q20pm_actions *actions);

/* Calls made into the not-yet-ported BB10 provider stub. */
uint32_t q20pm_bb10_unported_calls(void);

/* A hardware mode by LPR and mode name, or NULL. */
struct q20pm_mode *q20pm_bb10_find(struct q20pm_bb10 *bb, const char *lpr,
				  const char *mode);

#endif /* Q20PM_BB10_BUILD_H */
