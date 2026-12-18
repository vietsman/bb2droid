/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/bb10_modes.h>

/*
 * Extracted from powermgr_asic_8960.so.  Do not edit by hand: the
 * values are read from the binary and kept here for the port and its
 * tests.  The LPR list has 13 entries because the memory region
 * 0x4fa00-0x50b00 could not be read through the provider; LPRs defined
 * there (pxo, vdd_dig_svs, cpu_vdd0/1) are referenced by the recipes
 * but absent below.
 */

#define C(v) { .tag = 1, .constant = (v) }
#define F(t, c, f)                                                            \
	{                                                                     \
		.tag = (t), .coeffs = (const void *)(c),                       \
		.fn = (uint32_t (*)(const void *, uint32_t))(f)                \
	}
#define Z { 0 }
#define M(l, i, n, p, e, x, bs, ba, bb, ea, xa, f, lk)                         \
	{ l, i, n, p, e, x, bs, ba, bb, ea, xa, f, lk }
#define L(n, d, c, a, m) { n, d, c, a, m }
#define R(n, c) { n, c }

const struct bb10_lpr_record bb10_lprs[] = {
	L("afab", 0x51814, 2, 0x51834, 0x1),
	L("l2_cache", 0x51ae4, 3, 0x51b0c, 0x1),
	L("mpm_rampup", 0x51dc8, 2, 0x51c38, 0x1),
	L("mpm_warmup", 0x51dd8, 2, 0x51d00, 0x1),
	L("rpm", 0x51e7c, 1, 0x51ef0, 0xffffffff),
	L("rpm_batch", 0x51e6c, 1, 0x51e8c, 0xffffffff),
	L("spm_core0", 0x51f64, 1, 0x51fd8, 0x1),
	L("spm_core1", 0x51f54, 1, 0x51f74, 0x2),
	L("swfi_core0", 0x52054, 3, 0x52198, 0x1),
	L("swfi_core1", 0x52044, 3, 0x5206c, 0x2),
	L("synth_core0", 0x522d4, 15, 0x522ec, 0x1),
	L("synth_core1", 0x522c4, 1, 0x522e4, 0x2),
	L("vdd_dig", 0x52374, 2, 0x52394, 0x1),
};
const size_t bb10_lpr_count = sizeof(bb10_lprs) / sizeof(bb10_lprs[0]);

const struct bb10_mode_record bb10_modes[] = {
	M("afab", 0, "afab_min_level", C(0x2a3a5), C(0x1), C(0x1), 1, 0x0, 0x1, 0x29551, 0x29509, 0x0, 0x0),
	M("afab", 1, "afab_nom_level", C(0x2a3a5), C(0x1), C(0x1), 1, 0x0, 0x1, 0x2950d, 0x2950b, 0x0, 0x0),
	M("l2_cache", 0, "no_retention", C(0x2a3a5), C(0x11), C(0x11), 1, 0x0, 0x11, 0x29657, 0x29639, 0x0, 0x0),
	M("l2_cache", 1, "gdhs", C(0x2a3a5), C(0xc), C(0xc), 1, 0x0, 0xc, 0x29641, 0x29631, 0x0, 0x0),
	M("l2_cache", 2, "retention", C(0x2a3a5), C(0xc), C(0xc), 1, 0x0, 0xc, 0x2966d, 0x29629, 0x0, 0x0),
	M("mpm_rampup", 0, "fast_rampup", Z, C(0x0), C(0x21), 1, 0x0, 0x0, 0x29691, 0x0, 0x0, 0x0),
	M("mpm_rampup", 1, "slow_rampup", Z, C(0x0), C(0x21), 1, 0x0, 0x0, 0x29693, 0x0, 0x0, 0x0),
	M("mpm_warmup", 0, "fast_warmup", Z, C(0x0), C(0x42), 1, 0x0, 0x0, 0x2968d, 0x0, 0x0, 0x0),
	M("mpm_warmup", 1, "slow_warmup", Z, C(0x0), C(0xc5), 1, 0x0, 0x0, 0x2968f, 0x0, 0x0, 0x0),
	M("rpm", 0, "handshake", Z, C(0x5), C(0x1), 1, 0x0, 0x1, 0x297f5, 0x0, 0x0, 0x0),
	M("rpm_batch", 0, "send_handshake", Z, C(0x6b), C(0x4f), 1, 0x0, 0x10, 0x297b9, 0x0, 0x0, 0x0),
	M("spm_core0", 0, "handshake_with_rpm", Z, C(0x2), C(0x2), 1, 0x0, 0x2, 0x298dd, 0x298b9, 0x0, 0x0),
	M("spm_core1", 0, "handshake_with_rpm", Z, C(0x2), C(0x2), 1, 0x0, 0x2, 0x298bd, 0x298bb, 0x0, 0x0),
	M("swfi_core0", 0, "clk_gate_with_ramp", C(0x2a3a5), C(0x1e), C(0xd), 1, 0x0, 0xd, 0x29957, 0x29931, 0x0, 0x0),
	M("swfi_core0", 1, "power_collapse", Z, C(0x5d), C(0x22), 1, 0x0, 0x22, 0x29921, 0x0, 0x0, 0x0),
	M("swfi_core0", 2, "l2cache_power_collapse", Z, C(0x5d), C(0x22), 1, 0x0, 0x22, 0x29999, 0x2990d, 0x0, 0x0),
	M("swfi_core1", 0, "clk_gate_with_ramp", C(0x2a3a5), C(0x1e), C(0xd), 1, 0x0, 0xd, 0x29939, 0x29929, 0x0, 0x0),
	M("swfi_core1", 1, "power_collapse", Z, C(0x5d), C(0x22), 1, 0x0, 0x22, 0x29919, 0x0, 0x0, 0x0),
	M("swfi_core1", 2, "l2cache_power_collapse", Z, C(0x5d), C(0x22), 1, 0x0, 0x22, 0x29975, 0x29901, 0x0, 0x0),
	M("vdd_dig", 0, "min_level_0", C(0x2a3a5), C(0x6), C(0xd), 1, 0x0, 0xd, 0x29a45, 0x29a41, 0x0, 0x0),
	M("vdd_dig", 1, "svs_min_level", C(0x2a3a5), C(0x6), C(0x7), 1, 0x0, 0x7, 0x299e7, 0x299e5, 0x0, 0x0),
};
const size_t bb10_mode_count = sizeof(bb10_modes) / sizeof(bb10_modes[0]);

const struct bb10_synth_recipe bb10_synth_recipes[] = {
	R("spm_core0.handshake_with_rpm + rpm.handshake +  pxo.shutdown + mpm_warmup.slow_warmup + vdd_dig.min_level_0 + mpm_rampup.slow_rampup + afab.afab_min_level + l2_cache.no_retention + rpm_batch.send_handshake + cpu_vdd0.power_collapse_rpmhs + swfi_core0.l2cache_power_collapse", 11),
	R("spm_core0.handshake_with_rpm + rpm.handshake +  pxo.shutdown + mpm_warmup.slow_warmup + vdd_dig_svs.svs_min_level + l2_cache.no_retention + afab.afab_min_level + rpm_batch.send_handshake + cpu_vdd0.power_collapse_rpmhs + swfi_core0.l2cache_power_collapse", 10),
	R("spm_core0.handshake_with_rpm + rpm.handshake +  pxo.shutdown + mpm_warmup.slow_warmup + vdd_dig_svs.svs_nom_level + l2_cache.no_retention + afab.afab_min_level + rpm_batch.send_handshake + cpu_vdd0.power_collapse_rpmhs + swfi_core0.l2cache_power_collapse", 10),
	R("spm_core0.handshake_with_rpm + rpm.handshake +  pxo.shutdown + mpm_warmup.slow_warmup + l2_cache.no_retention + afab.afab_min_level + rpm_batch.send_handshake + cpu_vdd0.power_collapse_rpmhs + swfi_core0.l2cache_power_collapse", 9),
	R("spm_core0.handshake_with_rpm + rpm.handshake +  vdd_dig_svs.svs_min_level + l2_cache.no_retention + afab.afab_min_level + rpm_batch.send_handshake + cpu_vdd0.power_collapse_rpmhs + swfi_core0.l2cache_power_collapse", 8),
	R("spm_core0.handshake_with_rpm + rpm.handshake +  vdd_dig_svs.svs_nom_level + l2_cache.no_retention + afab.afab_min_level + rpm_batch.send_handshake + cpu_vdd0.power_collapse_rpmhs + swfi_core0.l2cache_power_collapse", 8),
	R("spm_core0.handshake_with_rpm + rpm.handshake +  l2_cache.no_retention + afab.afab_min_level + rpm_batch.send_handshake + cpu_vdd0.power_collapse_rpmhs + swfi_core0.l2cache_power_collapse", 7),
	R("spm_core0.handshake_with_rpm + rpm.handshake +  pxo.shutdown + mpm_warmup.slow_warmup + vdd_dig.min_level_0 + mpm_rampup.slow_rampup + afab.afab_nom_level + l2_cache.no_retention + rpm_batch.send_handshake + cpu_vdd0.power_collapse_rpmhs + swfi_core0.l2cache_power_collapse", 11),
	R("spm_core0.handshake_with_rpm + rpm.handshake +  pxo.shutdown + mpm_warmup.slow_warmup + vdd_dig_svs.svs_min_level + l2_cache.no_retention + afab.afab_nom_level + rpm_batch.send_handshake + cpu_vdd0.power_collapse_rpmhs + swfi_core0.l2cache_power_collapse", 10),
	R("spm_core0.handshake_with_rpm + rpm.handshake +  pxo.shutdown + mpm_warmup.slow_warmup + vdd_dig_svs.svs_nom_level + l2_cache.no_retention + afab.afab_nom_level + rpm_batch.send_handshake + cpu_vdd0.power_collapse_rpmhs + swfi_core0.l2cache_power_collapse", 10),
	R("spm_core0.handshake_with_rpm + rpm.handshake +  pxo.shutdown + mpm_warmup.slow_warmup + l2_cache.no_retention + afab.afab_nom_level + rpm_batch.send_handshake + cpu_vdd0.power_collapse_rpmhs + swfi_core0.l2cache_power_collapse", 9),
	R("spm_core0.handshake_with_rpm + rpm.handshake +  vdd_dig_svs.svs_min_level + l2_cache.no_retention + afab.afab_nom_level + rpm_batch.send_handshake + cpu_vdd0.power_collapse_rpmhs + swfi_core0.l2cache_power_collapse", 8),
	R("spm_core0.handshake_with_rpm + rpm.handshake +  vdd_dig_svs.svs_nom_level + l2_cache.no_retention + afab.afab_nom_level + rpm_batch.send_handshake + cpu_vdd0.power_collapse_rpmhs + swfi_core0.l2cache_power_collapse", 8),
	R("spm_core0.handshake_with_rpm + rpm.handshake +  l2_cache.no_retention + afab.afab_nom_level + rpm_batch.send_handshake + cpu_vdd0.power_collapse_rpmhs + swfi_core0.l2cache_power_collapse", 7),
	R("cpu_vdd0.power_collapse + swfi_core0.power_collapse", 2),
	R("spm_core1.handshake_with_rpm + rpm.handshake +  rpm_batch.send_handshake + cpu_vdd1.power_collapse_rpmhs + swfi_core1.l2cache_power_collapse", 5),
};
const size_t bb10_synth_recipe_count =
	sizeof(bb10_synth_recipes) / sizeof(bb10_synth_recipes[0]);
