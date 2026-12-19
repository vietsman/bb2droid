/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#ifndef Q20PM_BB10_MODES_H
#define Q20PM_BB10_MODES_H

#include <q20pm/lpr.h>

/*
 * The sleep mode inventory extracted from powermgr_asic_8960.so
 * (sha256 6ad5c78f3a269e77e9e7fe2d6f071a4a6d841647d92ec1ba20c7ee3e4b1dacea).
 *
 * Sources in the binary:
 *   LPR descriptors      {name, mode_count, modes, core_mask}
 *   mode records         arrays of 100-byte records walked by
 *                        CLprRegistry_registerLpr 0x26e8c
 *   composite recipes    CLpr_createSynth 0x266b4 entries
 *                        {recipe string, component count}
 *
 * Provider fields keep the binary's encoding: tag 1 means the value is
 * the constant, tags 2 and 3 mean fn(coeffs, x)
 * (CLprm_getLPRMLatency 0x27a74).
 *
 * Action addresses are ELF virtual addresses with the Thumb bit set;
 * q20pm_bb10_bind_actions maps them to the ported action functions.
 */

struct bb10_lpr_record {
	const char *name;
	uint32_t descriptor;      /* address of the LPR descriptor */
	uint32_t mode_count;
	uint32_t modes;           /* address of the mode record array */
	uint32_t core_mask;
};

struct bb10_mode_record {
	const char *lpr;
	unsigned int index;
	const char *name;
	struct q20pm_provider power;
	struct q20pm_provider enter;
	struct q20pm_provider exit;
	uint32_t backoff_selector;
	uint32_t backoff_field_a; /* record +0x3c */
	uint32_t backoff_field_b; /* record +0x40 */
	uint32_t enter_action;
	uint32_t exit_action;
	uint32_t flags;
	uint32_t lock_id;
};

struct bb10_synth_recipe {
	const char *name;
	uint32_t component_count;
};

extern const struct bb10_lpr_record bb10_lprs[];
extern const size_t bb10_lpr_count;
extern const struct bb10_mode_record bb10_modes[];
extern const size_t bb10_mode_count;
extern const struct bb10_synth_recipe bb10_synth_recipes[];
extern const size_t bb10_synth_recipe_count;

#endif /* Q20PM_BB10_MODES_H */
