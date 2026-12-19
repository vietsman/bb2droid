/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/bb10_modes.h>

/*
 * Extracted from powermgr_asic_8960.so.  Do not edit by hand: the
 * values are read from the binary and kept here for the port and its
 * tests.
 *
 * Addresses are ELF virtual addresses of the loaded image: the first
 * segment (code, read-only data) has vaddr == file offset, the second
 * (writable data) has vaddr == file offset + 0x1000.
 *
 * The LPR list has 13 entries: the memory the provider could not read
 * in earlier sessions is now covered, but pxo, vdd_dig_svs and
 * cpu_vdd0/1 are not defined in this build's readable tables - the
 * recipes reference them by name and the builder resolves what exists.
 */

#define P(t, c, f) { .tag = (t), .coeffs = (const void *)(c), .fn = (uint32_t (*)(const void *, uint32_t))(f) }
#define Z { 0 }
#define M(l, i, n, p, e, x, bs, ba, bb, ea, xa, f, lk)                         \
	{ l, i, n, p, e, x, bs, ba, bb, ea, xa, f, lk }
#define L(n, d, c, a, m) { n, d, c, a, m }
#define R(n, c) { n, c }

const struct bb10_lpr_record bb10_lprs[] = {
	L("afab", 0x41814, 2, 0x41834, 0x1),
	L("l2_cache", 0x41ae4, 3, 0x41b0c, 0x1),
	L("mpm_rampup", 0x41dc8, 2, 0x41c38, 0x1),
	L("mpm_warmup", 0x41dd8, 2, 0x41d00, 0x1),
	L("rpm", 0x41e7c, 1, 0x41ef0, 0xffffffff),
	L("rpm_batch", 0x41e6c, 1, 0x41e8c, 0xffffffff),
	L("spm_core0", 0x41f64, 1, 0x41fd8, 0x1),
	L("spm_core1", 0x41f54, 1, 0x41f74, 0x2),
	L("swfi_core0", 0x42054, 3, 0x42198, 0x1),
	L("swfi_core1", 0x42044, 3, 0x4206c, 0x2),
	L("synth_core0", 0x422d4, 15, 0x422ec, 0x1),
	L("synth_core1", 0x422c4, 1, 0x422e4, 0x2),
	L("vdd_dig", 0x42374, 2, 0x42394, 0x1),
};
const size_t bb10_lpr_count = sizeof(bb10_lprs) / sizeof(bb10_lprs[0]);

const struct bb10_mode_record bb10_modes[] = {
	M("afab", 0, "afab_min_level", P(1, 0x41824, 0x1a3a5), P(1, 0x0, 0x1), P(1, 0x0, 0x1), 1, 0x0, 0x1, 0x19551, 0x19509, 0x0, 0x0),
	M("afab", 1, "afab_nom_level", P(1, 0x4182c, 0x1a3a5), P(1, 0x0, 0x1), P(1, 0x0, 0x1), 1, 0x0, 0x1, 0x1950d, 0x1950b, 0x0, 0x0),
	M("l2_cache", 0, "no_retention", P(1, 0x41af4, 0x1a3a5), P(1, 0x0, 0x11), P(1, 0x0, 0x11), 1, 0x0, 0x11, 0x19657, 0x19639, 0x0, 0x0),
	M("l2_cache", 1, "gdhs", P(1, 0x41afc, 0x1a3a5), P(1, 0x0, 0xc), P(1, 0x0, 0xc), 1, 0x0, 0xc, 0x19641, 0x19631, 0x0, 0x0),
	M("l2_cache", 2, "retention", P(1, 0x41b04, 0x1a3a5), P(1, 0x0, 0xc), P(1, 0x0, 0xc), 1, 0x0, 0xc, 0x1966d, 0x19629, 0x0, 0x0),
	M("mpm_rampup", 0, "fast_rampup", Z, P(1, 0x0, 0x0), P(1, 0x0, 0x21), 1, 0x0, 0x0, 0x19691, 0x0, 0x0, 0x0),
	M("mpm_rampup", 1, "slow_rampup", Z, P(1, 0x0, 0x0), P(1, 0x0, 0x21), 1, 0x0, 0x0, 0x19693, 0x0, 0x0, 0x0),
	M("mpm_warmup", 0, "fast_warmup", Z, P(1, 0x0, 0x0), P(1, 0x0, 0x42), 1, 0x0, 0x0, 0x1968d, 0x0, 0x0, 0x0),
	M("mpm_warmup", 1, "slow_warmup", Z, P(1, 0x0, 0x0), P(1, 0x0, 0xc5), 1, 0x0, 0x0, 0x1968f, 0x0, 0x0, 0x0),
	M("rpm", 0, "handshake", Z, P(1, 0x0, 0x5), P(1, 0x0, 0x1), 1, 0x0, 0x1, 0x197f5, 0x0, 0x0, 0x0),
	M("rpm_batch", 0, "send_handshake", Z, P(1, 0x0, 0x6b), P(1, 0x0, 0x4f), 1, 0x0, 0x10, 0x197b9, 0x0, 0x0, 0x0),
	M("spm_core0", 0, "handshake_with_rpm", Z, P(1, 0x0, 0x2), P(1, 0x0, 0x2), 1, 0x0, 0x2, 0x198dd, 0x198b9, 0x0, 0x0),
	M("spm_core1", 0, "handshake_with_rpm", Z, P(1, 0x0, 0x2), P(1, 0x0, 0x2), 1, 0x0, 0x2, 0x198bd, 0x198bb, 0x0, 0x0),
	M("swfi_core0", 0, "clk_gate_with_ramp", P(1, 0x42064, 0x1a3a5), P(1, 0x0, 0x1e), P(1, 0x0, 0xd), 1, 0x0, 0xd, 0x19957, 0x19931, 0x0, 0x0),
	M("swfi_core0", 1, "power_collapse", Z, P(1, 0x0, 0x5d), P(1, 0x0, 0x22), 1, 0x0, 0x22, 0x19921, 0x0, 0x0, 0x0),
	M("swfi_core0", 2, "l2cache_power_collapse", Z, P(1, 0x0, 0x5d), P(1, 0x0, 0x22), 1, 0x0, 0x22, 0x19999, 0x1990d, 0x0, 0x0),
	M("swfi_core1", 0, "clk_gate_with_ramp", P(1, 0x42064, 0x1a3a5), P(1, 0x0, 0x1e), P(1, 0x0, 0xd), 1, 0x0, 0xd, 0x19939, 0x19929, 0x0, 0x0),
	M("swfi_core1", 1, "power_collapse", Z, P(1, 0x0, 0x5d), P(1, 0x0, 0x22), 1, 0x0, 0x22, 0x19919, 0x0, 0x0, 0x0),
	M("swfi_core1", 2, "l2cache_power_collapse", Z, P(1, 0x0, 0x5d), P(1, 0x0, 0x22), 1, 0x0, 0x22, 0x19975, 0x19901, 0x0, 0x0),
	M("vdd_dig", 0, "min_level_0", P(1, 0x42384, 0x1a3a5), P(1, 0x0, 0x6), P(1, 0x0, 0xd), 1, 0x0, 0xd, 0x19a45, 0x19a41, 0x0, 0x0),
	M("vdd_dig", 1, "svs_min_level", P(1, 0x4238c, 0x1a3a5), P(1, 0x0, 0x6), P(1, 0x0, 0x7), 1, 0x0, 0x7, 0x199e7, 0x199e5, 0x0, 0x0),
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
