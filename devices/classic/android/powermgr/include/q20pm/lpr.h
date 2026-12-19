/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#ifndef Q20PM_LPR_H
#define Q20PM_LPR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Model of the BB10 power manager's LPR engine, reconstructed from
 * powermgr_asic_8960.so (sha256 6ad5c78f3a269e77e9e7fe2d6f071a4a6d841647d92ec1ba20c7ee3e4b1dacea).
 *
 * An LPR ("low power resource", for example "rpm") owns modes, each an
 * LPRM ("low power resource mode", for example "rpm.handshake").  The
 * registry keeps them, tracks which are enabled per core, caches the
 * cheapest mode of a core by enter+exit latency, and the solver picks
 * the modes to enter for a sleep.
 *
 * Field roles were read from these functions:
 *   CLpr_createSynth                        0x266b4  LPR = {name, mode_count, modes, ...}
 *   CLprm_getEnterLatency / getExitLatency   0x27ac0 / 0x27be8
 *   CLprm_getPower                          0x27e48
 *   CLprm_getBackOffTime                    0x27d10
 *   CLprm_enter / CLprm_exit                0x27f68 / 0x280dc
 *   CLprRegistry_updateMinLatencyEnabledMode 0x27264
 *   CLprRegistry_getMinEnabledModeLatency    0x273ac
 *   sleep_legacy_solver_fcn                 0x292f0
 *
 * This is a behavioural model, not a byte-for-byte image of the QNX
 * structures: the port must produce the same decisions, not the same
 * memory layout.
 */

#define Q20PM_CORES 2

typedef uint32_t q20pm_tick_t;

/*
 * A latency or power value.  CLprm_getLPRMLatency 0x27a74 defines the
 * tags: 1 carries the value in the function slot, 2 and 3 call
 * fn(coeffs, x), anything else is zero.
 */
struct q20pm_provider {
	const void *coeffs;
	uint32_t tag;
	union {
		uint32_t constant;
		uint32_t (*fn)(const void *coeffs, uint32_t x);
	};
};

/* Aggregate latency flags of a mode, CLprm word 3, maintained by
 * CLprm_addComponentMode 0x288d8 and tested by
 * CLprm_hasConstantLatencies 0x282b8. */
#define Q20PM_LAT_ENTER_CONSTANT   0x1u
#define Q20PM_LAT_EXIT_CONSTANT    0x100u
#define Q20PM_LAT_BACKOFF_CONSTANT 0x10000u
#define Q20PM_LAT_ALL_CONSTANT     (Q20PM_LAT_ENTER_CONSTANT | Q20PM_LAT_EXIT_CONSTANT | Q20PM_LAT_BACKOFF_CONSTANT)

/*
 * Per-core memo of a provider's result for one level, as kept at +0x5c in
 * the binary.  CLprm_getEnterLatency indexes it as level[core],
 * latency[core+2]; exit, backoff and power use the same block at higher
 * slots.
 */
struct q20pm_latency_cache {
	uint32_t level[Q20PM_CORES];
	q20pm_tick_t enter[Q20PM_CORES];
	q20pm_tick_t exit[Q20PM_CORES];
	q20pm_tick_t backoff[Q20PM_CORES];
	uint32_t power[Q20PM_CORES];
};

struct q20pm_lpr;

/* Mode flags at +0x44 (word 0x11). */
#define Q20PM_MODE_ALWAYS   0x1u /* act on every enter/exit, ignore refcount */
#define Q20PM_MODE_NO_LOCK  0x2u /* do not take lock_id around the action */

struct q20pm_mode {
	const char *name;

	/* Enter, exit, power and backoff providers. */
	struct q20pm_provider enter_latency;
	struct q20pm_provider exit_latency;
	struct q20pm_provider power;
	struct q20pm_provider backoff;

	/* +0x38: 0 uses the exit provider as the backoff time, otherwise
	 * the backoff provider.  See CLprm_getBackOffTime. */
	uint32_t backoff_selector;

	/* Container support: a mode with components sums over them. */
	const struct q20pm_mode *const *components;
	size_t component_count;

	/* Aggregate latency flags (CLprm word 3): which of enter, exit
	 * and backoff are constant. */
	uint32_t latency_flags;

	/* Cached provider results, shared by all component lists that use
	 * this mode; NULL when the mode does not cache. */
	struct q20pm_latency_cache *cache;

	/* Enter action, called with the remaining sleep duration (+0x30). */
	void (*enter)(q20pm_tick_t duration);

	/* Exit action (+0x34). */
	void (*exit)(void);

	/* Enter/exit bookkeeping, from CLprm_enter/CLprm_exit. */
	uint32_t flags;              /* +0x44 */
	uint32_t lock_id;            /* +0x48 */
	int32_t refcount;            /* +0x4c */
	q20pm_tick_t last_enter;     /* +0x54 */
	uint32_t enter_count;        /* +0x58 */
	struct q20pm_lpr *parent;    /* LPR this mode belongs to */

	/* Entered-component stack (CLprm +0x10, count +0x3c) and the
	 * remaining duration (+0x14). */
	struct q20pm_mode **entered;
	size_t entered_count;
	q20pm_tick_t duration;
};

/*
 * Platform hooks.  The Android layer overrides them; the host default
 * uses a settable tick counter and no-op locks.
 */
q20pm_tick_t q20pm_timetick(void);
void q20pm_set_timetick(q20pm_tick_t (*fn)(void));
void q20pm_lock(uint32_t lock_id);
void q20pm_unlock(uint32_t lock_id);
void q20pm_set_lock_hooks(void (*lock)(uint32_t), void (*unlock)(uint32_t));

/* Logging hook, one line per event; the level is the BB10 verbosity. */
void q20pm_set_log_hook(void (*fn)(int level, const char *message));

/*
 * The core the calling thread runs on.  The binary uses
 * Core_GetCurrCoreID(); the port keeps it injectable so host tests can
 * drive both cores.
 */
unsigned int q20pm_current_core(void);
void q20pm_set_current_core(unsigned int core);

/* True when every component has constant latencies (CLprm_hasConstantLatencies). */
bool q20pm_mode_has_constant_latencies(const struct q20pm_mode *mode);

q20pm_tick_t q20pm_mode_enter_latency(struct q20pm_mode *mode, uint32_t x,
				     uint32_t level);
q20pm_tick_t q20pm_mode_exit_latency(struct q20pm_mode *mode, uint32_t x,
				    uint32_t level);
q20pm_tick_t q20pm_mode_backoff(struct q20pm_mode *mode, uint32_t x,
			       uint32_t level);
int32_t q20pm_mode_power(struct q20pm_mode *mode, uint32_t x, uint32_t level);

/*
 * Enter (CLprm_enter 0x27f68) or exit (CLprm_exit 0x280dc) every component
 * of mode, in order or reverse order.  Each component's action runs when
 * its refcount crosses zero on enter or one on exit, unless the mode has
 * Q20PM_MODE_ALWAYS.  The duration passed to enter actions shrinks by the
 * time spent so far.
 */
void q20pm_mode_enter(struct q20pm_mode *mode, q20pm_tick_t duration);
void q20pm_mode_exit(struct q20pm_mode *mode);

/*
 * Enter every mode of a sleep set with the same duration, then reverse
 * the set in place so iterating it again exits the modes in the right
 * order (sleep_modes_enter_and_reverse 0x1a47a).
 */
void q20pm_modes_enter_and_reverse(struct q20pm_mode **modes, size_t count,
				   q20pm_tick_t duration);

struct q20pm_registry;

struct q20pm_lpr {
	const char *name;

	/* LPR +0x0c: counter read by CLprm_enter/CLprm_exit to decide
	 * whether a mode's timestamp is updated. */
	uint32_t counter;

	/* Cores on which this LPR is enabled (LPR +0x40 in the binary). */
	uint32_t core_mask;

	/* Registry this LPR belongs to (LPR +0x3c). */
	struct q20pm_registry *registry;

	struct q20pm_mode **modes;
	size_t mode_count;
};

struct q20pm_registry {
	struct q20pm_lpr **lprs;
	size_t lpr_count;

	/* Cheapest mode of each core, or NULL when it must be recomputed
	 * (registry +0x50). */
	struct q20pm_mode *min_mode[Q20PM_CORES];
};

/*
 * Recompute min_mode[] for every core enabled in lpr->core_mask, exactly
 * as CLprRegistry_updateMinLatencyEnabledMode does: a core's cached mode
 * is the minimum enter+exit latency over every mode of every LPR in it,
 * and is dropped when any mode has non-constant latencies.
 */
void q20pm_registry_update_min_latency(struct q20pm_registry *registry,
				       struct q20pm_lpr *lpr);

/*
 * Total enter+exit latency of the current core's cheapest mode.  Falls
 * back to scanning the core's LPRs when nothing is cached; returns
 * 0xffffffff when a scan finds no mode, 0 when the core has no LPRs.
 */
uint32_t q20pm_registry_min_enabled_latency(struct q20pm_registry *registry,
					   uint32_t x, uint32_t level);

#endif /* Q20PM_LPR_H */
