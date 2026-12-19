/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#ifndef Q20PM_ACTIONS_H
#define Q20PM_ACTIONS_H

#include <q20pm/lpr.h>

#include <stddef.h>
#include <stdint.h>

/*
 * The action functions of the BB10 sleep modes, ported from
 * powermgr_asic_8960.so (IDA addresses: Ghidra addresses minus 0x10000).
 *
 * Every action is expressed through q20pm_action_ops so the Android
 * platform layer can bind them to /dev/mem mappings and kernel calls,
 * and the host tests can record them.
 */

struct q20pm_action_ops {
	void (*rpmsleep_begin)(void);
	void (*rpmsleep_put_sleep)(uint32_t resource, uint32_t size,
				  const void *data);
	void (*rpmsleep_end)(void);
	void (*rpmsleep_set_timed_trigger)(uint32_t relative);
	void (*spm_set_low_power_mode)(uint32_t lpm, uint32_t core);
	void (*spm_enable)(uint32_t core, uint32_t enable);
	void (*spm_set_rpm_bypass)(uint32_t core, uint32_t mode);
	void (*apps_shutdown)(uint32_t cpu, uint32_t mode);
	void (*tsens_disable)(void);
	void (*tsens_enable)(void);
	q20pm_tick_t (*timetick)(void);
};

struct q20pm_actions {
	const struct q20pm_action_ops *ops;
	uint32_t *deadline; /* two words, one per core (off_412B8) */
	uint32_t l2_count;  /* dword_4A210 */
	uint32_t l2_flag;   /* off_412E8 target */
	uint32_t selector[3]; /* rpm invalidation selectors (dword_4A204) */
};

void q20pm_actions_init(struct q20pm_actions *actions,
			const struct q20pm_action_ops *ops, uint32_t *deadline);

/* afab 0x19550/0x19508, 0x1950c/0x1950a */
void q20pm_afab_min_enter(struct q20pm_actions *a);
void q20pm_afab_min_exit(struct q20pm_actions *a);
void q20pm_afab_nom_enter(struct q20pm_actions *a);
void q20pm_afab_nom_exit(struct q20pm_actions *a);

/* l2_cache 0x19656/0x19638, 0x19640/0x19630, 0x1966c/0x19628 */
void q20pm_l2_no_retention_enter(struct q20pm_actions *a);
void q20pm_l2_no_retention_exit(struct q20pm_actions *a);
void q20pm_l2_gdhs_enter(struct q20pm_actions *a);
void q20pm_l2_gdhs_exit(struct q20pm_actions *a);
void q20pm_l2_retention_enter(struct q20pm_actions *a);
void q20pm_l2_retention_exit(struct q20pm_actions *a);

/* spm_core0 0x198dc (exit 0x198b8 is empty), spm_core1 0x198bc (0x198ba) */
void q20pm_spm_core0_handshake_enter(struct q20pm_actions *a, q20pm_tick_t duration);
void q20pm_spm_core0_handshake_exit(struct q20pm_actions *a);
void q20pm_spm_core1_handshake_enter(struct q20pm_actions *a, q20pm_tick_t duration);
void q20pm_spm_core1_handshake_exit(struct q20pm_actions *a);

/* rpm 0x197f4, rpm_batch 0x197b8 */
void q20pm_rpm_handshake_enter(struct q20pm_actions *a);
void q20pm_rpm_batch_send_handshake_enter(struct q20pm_actions *a);

/* swfi_core0 0x19956/0x19930, 0x19920, 0x19998/0x1990c */
void q20pm_swfi0_clk_gate_enter(struct q20pm_actions *a);
void q20pm_swfi0_clk_gate_exit(struct q20pm_actions *a);
void q20pm_swfi0_power_collapse_enter(struct q20pm_actions *a);
void q20pm_swfi0_l2cache_power_collapse_enter(struct q20pm_actions *a);
void q20pm_swfi0_l2cache_power_collapse_exit(struct q20pm_actions *a);

/* swfi_core1 0x19938/0x19928, 0x19918, 0x19974/0x19900 */
void q20pm_swfi1_clk_gate_enter(struct q20pm_actions *a);
void q20pm_swfi1_clk_gate_exit(struct q20pm_actions *a);
void q20pm_swfi1_power_collapse_enter(struct q20pm_actions *a);
void q20pm_swfi1_l2cache_power_collapse_enter(struct q20pm_actions *a);
void q20pm_swfi1_l2cache_power_collapse_exit(struct q20pm_actions *a);

/* vdd_dig 0x19a44/0x19a40, 0x199e6/0x199e4 */
void q20pm_vdd_dig_min_enter(struct q20pm_actions *a);
void q20pm_vdd_dig_min_exit(struct q20pm_actions *a);
void q20pm_vdd_dig_svs_min_enter(struct q20pm_actions *a);
void q20pm_vdd_dig_svs_min_exit(struct q20pm_actions *a);

#endif /* Q20PM_ACTIONS_H */
