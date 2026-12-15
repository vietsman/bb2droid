// SPDX-License-Identifier: GPL-2.0-only
/* Copyright The bb2droid Authors */
/*
 * BlackBerry Classic (Q20): deep system suspend through the RPM, the SPMs,
 * the MPM and TrustZone (CONFIG_Q20_SUSPEND, test configuration only).
 *
 * BB10 does not stop at a WFI.  Its power manager (devpm-msm8960.so + the
 * Qualcomm QNP library powermgr_asic_8960.so) puts the AP into RPM-assisted
 * power collapse: the SPM sequences of this file, the RPM sleep set with
 * VDD_DIG on SMPS3 and VDD_MEM on LDO25, the MPM wakeup map and a TrustZone
 * warm-boot address.  The board data below is the Qualcomm 8960 reference
 * (board-8960.c); the SPM byte sequences are the ones found in BB10's
 * powermgr_asic_8960.so, and the RPM rails are the ones its
 * libpmic_npa-classicna.so defines for this phone.
 *
 * Everything here is off unless the command line says q20_suspend=deep.
 * q20_suspend=survey only reads: the RPM firmware version, the MPM
 * registers and the SCM version and calls.  No write happens before the
 * RPM firmware version has matched the driver, and suspend stays refused
 * (board-q20-awake.c) until every step below has succeeded.
 *
 * The stock suspend path then runs msm_pm_enter() with CPU0's power collapse
 * enabled: msm_rpmrs_enter_sleep() sends the sleep set, msm_pm_power_collapse()
 * programs the SPM and the TrustZone boot address, and the RPM brings the AP
 * back through the MPM on the next wakeup or on the sleep time requested in
 * /sys/module/pm_8x60/parameters/sleep_time_override.
 *
 * Not handled here: the PMIC "TFT" watchdog and the TrustZone secure
 * watchdog.  A test suspend must stay below their deadlines (53 s and about
 * 600 s); board-q20-tft.c and board-q20-tzwdt.c own those watchdogs.
 */
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/errno.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/types.h>
#include <linux/module.h>
#include <linux/interrupt.h>
#include <linux/irq.h>

#include <asm/mach-types.h>
#include <mach/msm_iomap.h>
#include <mach/rpm.h>
#include <mach/mpm.h>
#include <mach/scm.h>
#include <mach/irqs-8960.h>
#include <mach/q20_suspend.h>
#include "scm-boot.h"
#include <mach/q20_breadcrumb.h>

#include "pm.h"
#include "pm-boot.h"
#include "scm-boot.h"
#include "rpm_resources.h"
#include "spm.h"

/*
 * The Classic's memory PAM rail is LDO25 (pm_pam_mem_a_ldo25 in
 * libpmic_npa-classicna.so); the reference board-8960 table uses LDO24.
 * The command line can select the other one for a test without rebuilding
 * the kernel: q20_rpm_mem=24|25 (default 25).
 */
static int q20_rpm_mem = 25;

static int __init q20_rpm_mem_setup(char *p)
{
	if (!p)
		return -EINVAL;
	if (!strcmp(p, "24"))
		q20_rpm_mem = 24;
	else if (!strcmp(p, "25"))
		q20_rpm_mem = 25;
	else
		return -EINVAL;
	return 0;
}
early_param("q20_rpm_mem", q20_rpm_mem_setup);

/*
 * The RPM sleep table has nine levels.  A test can stop at an earlier one
 * with q20_rpm_levels=<n>: 4 is the first RPM-assisted power collapse with
 * VDD still on, 9 is the full table (default).  This lets the first test
 * avoid the deepest VDD_MEM/VDD_DIG corners without a rebuild.
 */
static int q20_rpm_levels = 9;

static int __init q20_rpm_levels_setup(char *p)
{
	unsigned long v;

	if (!p || kstrtoul(p, 10, &v) || v < 1 || v > 9)
		return -EINVAL;
	q20_rpm_levels = v;
	return 0;
}
early_param("q20_rpm_levels", q20_rpm_levels_setup);

/*
 * q20_tzstub=on: register a six-instruction stub in the preserved page as the
 * TrustZone warm-boot address instead of msm_pm_boot_entry.  The stub writes
 * 0x513203f3 to word 0x3f3 and loops, so after the reset the marker alone
 * says whether TrustZone resumed the AP at the registered physical address;
 * it does not touch the saved state, the boot vector or the resume page table.
 * The stub then spins until the AP watchdog bites.
 */
static const u32 q20_tz_stub_words[] = {
	0xe30003f3,	/* movw	r0, #0x03f3		*/
	0xe3450132,	/* movt	r0, #0x5132		*/
	0xe3001c00,	/* movw	r1, #0xc000		*/
	0xe34b1fef,	/* movt	r1, #0xbfef		*/
	0xe5810fcc,	/* str	r0, [r1, #0xfcc]	*/
	0xeafffffe,	/* 1:	b 1b			*/
};
static bool q20_tz_stub;
static int __init q20_tzstub_setup(char *p)
{
	if (p && !strcmp(p, "on"))
		q20_tz_stub = true;
	return 0;
}
early_param("q20_tzstub", q20_tzstub_setup);

/*
 * q20_pc=both|idle|suspend|manual: which power-collapse entries the deep
 * init enables.  q20_pc=suspend keeps the idle entry off so the board does
 * not collapse during boot (the early idle only has a ~3 ms timer and picks
 * the GDHS level); the test init then suspends once with a long timer and
 * the solver reaches the HSFS_OPEN (L2 power-collapse) level.
 */
enum { Q20_PC_BOTH, Q20_PC_IDLE, Q20_PC_SUSPEND, Q20_PC_MANUAL, Q20_PC_CPU1 };
static int q20_pc_mode = Q20_PC_BOTH;
static int __init q20_pc_setup(char *p)
{
	if (p && !strcmp(p, "both"))
		q20_pc_mode = Q20_PC_BOTH;
	else if (p && !strcmp(p, "idle"))
		q20_pc_mode = Q20_PC_IDLE;
	else if (p && !strcmp(p, "suspend"))
		q20_pc_mode = Q20_PC_SUSPEND;
	else if (p && !strcmp(p, "manual"))
		q20_pc_mode = Q20_PC_MANUAL;
	else if (p && !strcmp(p, "cpu1"))
		q20_pc_mode = Q20_PC_CPU1;
	else
		return -EINVAL;
	return 0;
}
early_param("q20_pc", q20_pc_setup);

/*
 * q20_wake=mpm: arm MPM pin 5 for the idle and suspend wake sets.  Pin 5 is
 * GPIO 104, the PM8922 interrupt line (board-8960-pmic.c), so a short power
 * key press brings the AP back without any PMIC driver in Linux.  The pin is
 * level low, which is also the reset value of the MPM polarity/detect bits.
 */
static bool q20_wake_mpm;
static int __init q20_wake_setup(char *p)
{
	if (p && !strcmp(p, "mpm"))
		q20_wake_mpm = true;
	return 0;
}
early_param("q20_wake", q20_wake_setup);

/* ------------------------------------------------------------------ */
/* SPM data: BB10's live SAW2 and sequence memory (C1A2, 2026-12-14)    */
/* ------------------------------------------------------------------ */
/*
 * Read with physmem-read on BLACKBERRY-C1A2 while BB10 was running:
 *   SAW0 0x02089000 / SAW1 0x02099000: CFG +0x08 0x1F, SPM_CTL +0x20 0,
 *     PMIC_DLY +0x24 0x02000204, PMIC_DATA_0 +0x28 0x00600090,
 *     PMIC_DATA_1 +0x2C 0x00000010.
 *   sequence memory +0x80: 03 0F (WFI), then the two power-collapse
 *     sequences at +0x82 and +0x90, and no retention sequence.
 *   L2 0x02012000: SPM_CTL/PMIC_DLY/PMIC_DATA all zero; sequence memory
 *     03 0F, then GDHS at +0x82 and PC at +0x90.
 *
 * The Qualcomm reference values this file first copied (SPM_CTL 1, PMIC_DLY
 * 0x03020004, PMIC_DATA 0x0084009C/0x00A4001C) are for the PM8921 reference
 * PMIC, not the PM8922 this phone was handed over with.  The sequence bytes
 * are the same; the mode order below keeps WFI, PC-without-RPM and PC-with-RPM
 * at BB10's start addresses, with retention (unused) after them.
 *
 * The PMIC data words below are the eMMC phone's own live SAW2 values
 * (0x006000a4 / 0x00000024, read on BLACKBERRY-976E at boot) rather than the
 * C1A2 values (0x00600090 / 0x00000010) this file first used.  The SPM writes
 * them before it waits for the RPM handshake, so they must match this phone.
 */
static u8 q20_spm_wfi[] __initdata = {
	0x03, 0x0f,
};

static u8 q20_spm_retention[] __initdata = {
	0x00, 0x05, 0x03, 0x0D,
	0x0B, 0x00, 0x0f,
};

static u8 q20_spm_pc_no_rpm[] __initdata = {
	0x00, 0x24, 0x54, 0x10,
	0x09, 0x03, 0x01,
	0x10, 0x54, 0x30, 0x0C,
	0x24, 0x30, 0x0f,
};

static u8 q20_spm_pc_rpm[] __initdata = {
	0x00, 0x24, 0x54, 0x10,
	0x09, 0x07, 0x01, 0x0B,
	0x10, 0x54, 0x30, 0x0C,
	0x24, 0x30, 0x0f,
};

static struct msm_spm_seq_entry q20_spm_boot_seq[] __initdata = {
	[0] = {
		.mode = MSM_SPM_MODE_CLOCK_GATING,
		.notify_rpm = false,
		.cmd = q20_spm_wfi,
	},
	[1] = {
		.mode = MSM_SPM_MODE_POWER_COLLAPSE,
		.notify_rpm = false,
		.cmd = q20_spm_pc_no_rpm,
	},
	[2] = {
		.mode = MSM_SPM_MODE_POWER_COLLAPSE,
		.notify_rpm = true,
		.cmd = q20_spm_pc_rpm,
	},
	[3] = {
		.mode = MSM_SPM_MODE_POWER_RETENTION,
		.notify_rpm = false,
		.cmd = q20_spm_retention,
	},
};

static struct msm_spm_seq_entry q20_spm_secondary_seq[] __initdata = {
	[0] = {
		.mode = MSM_SPM_MODE_CLOCK_GATING,
		.notify_rpm = false,
		.cmd = q20_spm_wfi,
	},
	[1] = {
		.mode = MSM_SPM_MODE_POWER_COLLAPSE,
		.notify_rpm = false,
		.cmd = q20_spm_pc_no_rpm,
	},
	[2] = {
		.mode = MSM_SPM_MODE_POWER_COLLAPSE,
		.notify_rpm = true,
		.cmd = q20_spm_pc_rpm,
	},
	[3] = {
		.mode = MSM_SPM_MODE_POWER_RETENTION,
		.notify_rpm = false,
		.cmd = q20_spm_retention,
	},
};

static struct msm_spm_platform_data q20_spm_data[] __initdata = {
	[0] = {
		.reg_base_addr = MSM_SAW0_BASE,
		.reg_init_values[MSM_SPM_REG_SAW2_CFG] = 0x1F,
#if defined(CONFIG_MSM_AVS_HW)
		.reg_init_values[MSM_SPM_REG_SAW2_AVS_CTL] = 0x58589464,
		.reg_init_values[MSM_SPM_REG_SAW2_AVS_HYSTERESIS] = 0x00020000,
#endif
		.reg_init_values[MSM_SPM_REG_SAW2_SPM_CTL] = 0x00,
		.reg_init_values[MSM_SPM_REG_SAW2_PMIC_DLY] = 0x02000204,
		.reg_init_values[MSM_SPM_REG_SAW2_PMIC_DATA_0] = 0x006000a4,
		.reg_init_values[MSM_SPM_REG_SAW2_PMIC_DATA_1] = 0x00000024,
		.vctl_timeout_us = 50,
		.num_modes = ARRAY_SIZE(q20_spm_boot_seq),
		.modes = q20_spm_boot_seq,
	},
	[1] = {
		.reg_base_addr = MSM_SAW1_BASE,
		.reg_init_values[MSM_SPM_REG_SAW2_CFG] = 0x1F,
#if defined(CONFIG_MSM_AVS_HW)
		.reg_init_values[MSM_SPM_REG_SAW2_AVS_CTL] = 0x58589464,
		.reg_init_values[MSM_SPM_REG_SAW2_AVS_HYSTERESIS] = 0x00020000,
#endif
		.reg_init_values[MSM_SPM_REG_SAW2_SPM_CTL] = 0x00,
		.reg_init_values[MSM_SPM_REG_SAW2_PMIC_DLY] = 0x02000204,
		.reg_init_values[MSM_SPM_REG_SAW2_PMIC_DATA_0] = 0x006000a4,
		.reg_init_values[MSM_SPM_REG_SAW2_PMIC_DATA_1] = 0x00000024,
		.vctl_timeout_us = 50,
		.num_modes = ARRAY_SIZE(q20_spm_secondary_seq),
		.modes = q20_spm_secondary_seq,
	},
};

static u8 q20_l2_spm_wfi[] __initdata = {
	0x03, 0x0f,
};

static u8 q20_l2_spm_gdhs[] __initdata = {
	0x00, 0x20, 0x34, 0x64,
	0x48, 0x07, 0x48, 0x20,
	0x50, 0x64, 0x04, 0x34,
	0x50, 0x0f,
};

static u8 q20_l2_spm_pc[] __initdata = {
	0x00, 0x10, 0x34, 0x64,
	0x48, 0x07, 0x48, 0x10,
	0x50, 0x64, 0x04, 0x34,
	0x50, 0x0F,
};

static struct msm_spm_seq_entry q20_spm_l2_seq[] __initdata = {
	[0] = {
		.mode = MSM_SPM_L2_MODE_RETENTION,
		.notify_rpm = false,
		.cmd = q20_l2_spm_wfi,
	},
	[1] = {
		.mode = MSM_SPM_L2_MODE_GDHS,
		.notify_rpm = true,
		.cmd = q20_l2_spm_gdhs,
	},
	[2] = {
		.mode = MSM_SPM_L2_MODE_POWER_COLLAPSE,
		.notify_rpm = true,
		.cmd = q20_l2_spm_pc,
	},
};

static struct msm_spm_platform_data q20_spm_l2_data[] __initdata = {
	[0] = {
		.reg_base_addr = MSM_SAW_L2_BASE,
		.reg_init_values[MSM_SPM_REG_SAW2_SPM_CTL] = 0x00,
		.reg_init_values[MSM_SPM_REG_SAW2_PMIC_DLY] = 0x00000000,
		.reg_init_values[MSM_SPM_REG_SAW2_PMIC_DATA_0] = 0x00000000,
		.reg_init_values[MSM_SPM_REG_SAW2_PMIC_DATA_1] = 0x00000000,
		.modes = q20_spm_l2_seq,
		.num_modes = ARRAY_SIZE(q20_spm_l2_seq),
	},
};

/* ------------------------------------------------------------------ */
/* RPM sleep levels (Qualcomm 8960 reference, board-8960.c)            */
/* ------------------------------------------------------------------ */
static struct msm_rpmrs_level q20_rpmrs_levels[] __initdata = {
	{
		MSM_PM_SLEEP_MODE_WAIT_FOR_INTERRUPT,
		MSM_RPMRS_LIMITS(ON, ACTIVE, MAX, ACTIVE),
		true,
		1, 784, 180000, 100,
	},
	{
		MSM_PM_SLEEP_MODE_RETENTION,
		MSM_RPMRS_LIMITS(ON, ACTIVE, MAX, ACTIVE),
		true,
		415, 715, 340827, 475,
	},
	{
		MSM_PM_SLEEP_MODE_POWER_COLLAPSE_STANDALONE,
		MSM_RPMRS_LIMITS(ON, ACTIVE, MAX, ACTIVE),
		true,
		1300, 228, 1200000, 2000,
	},
	{
		MSM_PM_SLEEP_MODE_POWER_COLLAPSE,
		MSM_RPMRS_LIMITS(ON, GDHS, MAX, ACTIVE),
		false,
		2000, 138, 1208400, 3200,
	},
	{
		MSM_PM_SLEEP_MODE_POWER_COLLAPSE,
		MSM_RPMRS_LIMITS(ON, HSFS_OPEN, ACTIVE, RET_HIGH),
		false,
		6000, 119, 1850300, 9000,
	},
	{
		MSM_PM_SLEEP_MODE_POWER_COLLAPSE,
		MSM_RPMRS_LIMITS(OFF, GDHS, MAX, ACTIVE),
		false,
		9200, 68, 2839200, 16400,
	},
	{
		MSM_PM_SLEEP_MODE_POWER_COLLAPSE,
		MSM_RPMRS_LIMITS(OFF, HSFS_OPEN, MAX, ACTIVE),
		false,
		10300, 63, 3128000, 18200,
	},
	{
		MSM_PM_SLEEP_MODE_POWER_COLLAPSE,
		MSM_RPMRS_LIMITS(OFF, HSFS_OPEN, ACTIVE, RET_HIGH),
		false,
		18000, 10, 4602600, 27000,
	},
	{
		MSM_PM_SLEEP_MODE_POWER_COLLAPSE,
		MSM_RPMRS_LIMITS(OFF, HSFS_OPEN, RET_HIGH, RET_LOW),
		false,
		20000, 2, 5752000, 32000,
	},
};

static struct msm_rpmrs_platform_data q20_rpmrs_data __initdata = {
	.levels = q20_rpmrs_levels,
	.num_levels = ARRAY_SIZE(q20_rpmrs_levels),
	.vdd_mem_levels  = {
		[MSM_RPMRS_VDD_MEM_RET_LOW]	= 750000,
		[MSM_RPMRS_VDD_MEM_RET_HIGH]	= 750000,
		[MSM_RPMRS_VDD_MEM_ACTIVE]	= 1050000,
		[MSM_RPMRS_VDD_MEM_MAX]		= 1150000,
	},
	.vdd_dig_levels = {
		[MSM_RPMRS_VDD_DIG_RET_LOW]	= 500000,
		[MSM_RPMRS_VDD_DIG_RET_HIGH]	= 750000,
		[MSM_RPMRS_VDD_DIG_ACTIVE]	= 950000,
		[MSM_RPMRS_VDD_DIG_MAX]		= 1150000,
	},
	.vdd_mask = 0x7FFFFF,
	.rpmrs_target_id = {
		[MSM_RPMRS_ID_PXO_CLK]		= MSM_RPM_ID_PXO_CLK,
		[MSM_RPMRS_ID_L2_CACHE_CTL]	= MSM_RPM_ID_LAST,
		[MSM_RPMRS_ID_VDD_DIG_0]	= MSM_RPM_ID_PM8921_S3_0,
		[MSM_RPMRS_ID_VDD_DIG_1]	= MSM_RPM_ID_PM8921_S3_1,
		[MSM_RPMRS_ID_VDD_MEM_0]	= MSM_RPM_ID_PM8921_L25_0,
		[MSM_RPMRS_ID_VDD_MEM_1]	= MSM_RPM_ID_PM8921_L25_1,
		[MSM_RPMRS_ID_RPM_CTL]		= MSM_RPM_ID_RPM_CTL,
	},
};

static struct msm_pm_boot_platform_data q20_pm_boot_data __initdata = {
	.mode = MSM_PM_BOOT_CONFIG_TZ,
};

#define Q20_WAKE_MPM_PIN	5	/* GPIO 104, board-8960-pmic.c */

/*
 * TZ diagnostic page (libamss_asic_8960.so's tzdiag_pdbg_init maps physical
 * 0x2A03D720, whose first word points at 0x2A03D000).  The page starts with
 * 0x747a6461 ("tzda"), then the per-CPU power-collapse records at
 * 0xa4 + 0x18*CPU: entry counter, exit counter, PC entry, PC exit, warmboot
 * jump address, saved first instruction.  CPU0's record is all zero in BB10
 * (it never collapses CPU0); CPU1's holds 0x810a5414 and its counters.
 * q20_tzdiag=on logs the page; q20_tzprobe=on registers a distinct address
 * with each candidate warmboot flag and logs the page after every call, so
 * the slot each flag writes is visible without collapsing anything.
 */
#define Q20_TZDIAG_PHYS		0x2A03D000
#define Q20_TZDIAG_RECORD	0xA4
#define Q20_TZDIAG_STRIDE	0x18
#define Q20_TZDIAG_CPU_MAX	2

static bool q20_tzdiag, q20_tzprobe;
static int __init q20_tzdiag_setup(char *p)
{
	if (p && !strcmp(p, "on"))
		q20_tzdiag = true;
	return 0;
}
early_param("q20_tzdiag", q20_tzdiag_setup);

static int __init q20_tzprobe_setup(char *p)
{
	if (p && !strcmp(p, "on"))
		q20_tzprobe = true;
	return 0;
}
early_param("q20_tzprobe", q20_tzprobe_setup);

/*
 * q20_tzpage=on: write the marker stub's physical address and first
 * instruction into CPU0's TZ record (warmboot jump address, saved
 * instruction) instead of relying on scm_set_boot_addr(), which the probe
 * showed changes neither CPU's record.  If TZ reads that record on power
 * collapse, the stub runs and writes 0x513203f3 to word 0x3f3.
 */
static bool q20_tzpage;

/*
 * q20_tzimem=on: write the prepared SCM_BOOT_ADDR command that QNX keeps
 * at physical 0x2a03fc20 (id 0x401, flags, address) for CPU0, pointing it
 * at the marker stub, and send it from there.  The Q20's TrustZone may read
 * the boot address out of this IMEM request rather than out of the
 * kmalloc'd command buffer that scm_set_boot_addr() passes in DDR.
 */
static bool q20_tzimem;

/*
 * q20_fabsleep=on: put the APPS and SYSTEM fabric arbitration words into
 * the RPM sleep set at their minimum (0).  BB10's CPU0 suspend mode includes
 * afab.afab_min_level; the kernel's sleep set carries only the fabric halt
 * bit, so the RPM may still consider the fabric busy and never finish the
 * APPS sleep handshake.
 */
static int q20_fabsleep;
static int __init q20_fabsleep_setup(char *p)
{
	if (p && !strcmp(p, "on"))
		q20_fabsleep = true;
	return 0;
}
early_param("q20_fabsleep", q20_fabsleep_setup);
module_param_named(fabsleep, q20_fabsleep, int, 0644);

/*
 * q20_bb10set=1: use the exact sleep-set values captured from BB10's own
 * system suspend in the RPM request pages after the unplug/replug test.
 * The live request had S1 0x0092b128/0x069323e8, SMPS3
 * 0x0088339c/0x04800401, LDO24 0x008b71b0/0x00000401, Apps Fabric Clock
 * 0x6978, System Fabric Clock 0x1eb86, Daytona Fabric Clock 0xfa00 and
 * nonzero Apps/System Fabric Arbitration words.  Runtime-writable so one
 * Android boot can compare this set with the older one.
 */
static int q20_bb10_set;
module_param_named(bb10set, q20_bb10_set, int, 0644);

/*
 * q20_maskpm=1: do not keep the RPM APCC wake-up interrupt (IRQ 54) as a
 * wakeup source.  The suspended core then treats it as an ordinary IRQ and
 * the suspend core disables it, so a return proves the line is a spurious
 * wake; a hang proves it is the only wake path and must be deasserted
 * instead.  Runtime-writable, so both cases can be tried in one boot.
 */
static int q20_maskpm;
static int q20_maskpm_set(const char *val, const struct kernel_param *kp)
{
	int v, ret;

	ret = kstrtoint(val, 0, &v);
	if (ret)
		return ret;
	ret = irq_set_irq_wake(RPM_APCC_CPU0_WAKE_UP_IRQ, v ? 0 : 1);
	if (ret)
		return ret;
	q20_maskpm = !!v;
	pr_info("q20: maskpm=%d: IRQ %d wake %d\n", q20_maskpm,
		RPM_APCC_CPU0_WAKE_UP_IRQ, q20_maskpm ? 0 : 1);
	return 0;
}
static struct kernel_param_ops q20_maskpm_ops = {
	.set = q20_maskpm_set,
	.get = param_get_int,
};
module_param_cb(maskpm, &q20_maskpm_ops, &q20_maskpm, 0644);

static const u32 q20_bb10_apps_arb[12] = {
	[0] = 0x001e001e, [4] = 0x1f000000, [8] = 0x00001f00,
};
static const u32 q20_bb10_sys_arb[29] = {
	[0] = 0x001e001e, [6] = 0x1f000000, [14] = 0x00001f00,
};

/*
 * q20_rpminv=on: invalidate the stale RPM sleep-set votes before voting the
 * fabric words, like BB10's rpm.handshake LPR does.  BB10 writes the 3-word
 * selector mask fffefcff/ffffffff/ffffffff to RPM INVALIDATE_0..2 in the sleep
 * context (all selects except APPS_FABRIC_CLK, SYSTEM_FABRIC_CLK and
 * EBI1_CLK, which its sleep batch always votes).  The RPM firmware keeps its
 * sleep set across the BB10 handoff, so without this the Q20 keeps old BB10
 * sleep votes for every resource Linux does not vote itself.
 */
static int q20_rpminv;
static int __init q20_rpminv_setup(char *p)
{
	if (p && !strcmp(p, "on"))
		q20_rpminv = true;
	return 0;
}
early_param("q20_rpminv", q20_rpminv_setup);
module_param_named(rpminv, q20_rpminv, int, 0644);

/*
 * q20_railfix=on: send the RPM PMIC rail votes in the two-word request format
 * rpm-regulator-8960.c uses instead of putting the voltage in both words.
 * BB10's S3 vote is 0x008e7ef0/0x04800401 at 950 mV (uV | pull-down, then
 * ip=1, ia=1, pm=1, freq=4) and its LDO vote is 0x008b71b0/0x00000401 at
 * 750 mV (uV | pull-down, then ip=1, ia=1).
 */
int q20_rail_fix;
static int __init q20_railfix_setup(char *p)
{
	if (p && !strcmp(p, "on"))
		q20_rail_fix = 1;
	return 0;
}
early_param("q20_railfix", q20_railfix_setup);
module_param_named(railfix, q20_rail_fix, int, 0644);

u32 q20_rpm_fix_rail_vote(u32 id, u32 value)
{
	if (q20_bb10_set) {
		switch (id) {
		case MSM_RPM_ID_PM8921_S3_0:
			return 0x0088339c;
		case MSM_RPM_ID_PM8921_S3_1:
			return 0x04800401;
		case MSM_RPM_ID_PM8921_L24_0:
			return 0x008b71b0;
		case MSM_RPM_ID_PM8921_L24_1:
			return 0x00000401;
		default:
			break;
		}
	}
	if (!q20_rail_fix)
		return value;
	switch (id) {
	case MSM_RPM_ID_PM8921_S3_0:
	case MSM_RPM_ID_PM8921_L25_0:
		return (value & 0x007fffff) | 0x00800000;
	case MSM_RPM_ID_PM8921_L24_0:
		/* BB10's vdd_dig_svs.svs_min_level votes LDO24 at 950 mV. */
		if (q20_rpm_mem == 24)
			return 0x008e7ef0;
		return (value & 0x007fffff) | 0x00800000;
	case MSM_RPM_ID_PM8921_S3_1:
		return 0x04800401;
	case MSM_RPM_ID_PM8921_L24_1:
		return 0x00000401;
	case MSM_RPM_ID_PM8921_L25_1:
		return 0x00000401;
	default:
		return value;
	}
}

/*
 * Extra votes that BB10's CPU0 suspend mode puts in the same RPM sleep-set
 * request as the buffered timer, PXO and rail words:
 *   q20_rpminv=on   INVALIDATE_0..2 (fffefcff/ffffffff/ffffffff)
 *   q20_fabsleep=on Apps Fabric Clock, EBI1 Clock and System Fabric Clock
 *
 * BB10's afab.afab_min_level votes 0 to the Apps Fabric Clock and the EBI1
 * Clock; rpm_batch.send_handshake votes 0 to the System Fabric Clock and
 * then sends the whole set in one request.  Do not add RPM_CTL: the
 * invalidation mask marks selector 3 invalid, and voting it in the same
 * request makes the RPM reject the request with -ENOSPC.
 */
int q20_suspend_sleep_extra_count(void)
{
	int extra = q20_rpminv ? 3 : 0;

	if (q20_bb10_set)
		extra += 2 + 12 + 29 + 4;	/* S1 pair, ARB arrays, clocks */
	else if (q20_fabsleep)
		extra += 3;
	return extra;
}

int q20_suspend_sleep_extra(struct msm_rpm_iv_pair *req, int max)
{
	int n = 0;
	int i;

	if (q20_rpminv) {
		if (max < n + 3)
			return -EINVAL;
		req[n].id = MSM_RPM_ID_INVALIDATE_0;
		req[n++].value = 0xfffefcff;
		req[n].id = MSM_RPM_ID_INVALIDATE_0 + 1;
		req[n++].value = 0xffffffff;
		req[n].id = MSM_RPM_ID_INVALIDATE_0 + 2;
		req[n++].value = 0xffffffff;
	}
	if (q20_bb10_set) {
		if (max < n + 2 + 12 + 29 + 4)
			return -EINVAL;
		req[n].id = MSM_RPM_ID_PM8921_S1_0;
		req[n++].value = 0x0092b128;
		req[n].id = MSM_RPM_ID_PM8921_S1_0 + 1;
		req[n++].value = 0x069323e8;
		for (i = 0; i < ARRAY_SIZE(q20_bb10_apps_arb); i++) {
			req[n].id = MSM_RPM_ID_APPS_FABRIC_ARB_0 + i;
			req[n++].value = q20_bb10_apps_arb[i];
		}
		for (i = 0; i < ARRAY_SIZE(q20_bb10_sys_arb); i++) {
			req[n].id = MSM_RPM_ID_SYSTEM_FABRIC_ARB_0 + i;
			req[n++].value = q20_bb10_sys_arb[i];
		}
		req[n].id = MSM_RPM_ID_APPS_FABRIC_CLK;
		req[n++].value = 0x00006978;
		req[n].id = MSM_RPM_ID_SYSTEM_FABRIC_CLK;
		req[n++].value = 0x0001eb86;
		req[n].id = MSM_RPM_ID_DAYTONA_FABRIC_CLK;
		req[n++].value = 0x0000fa00;
		req[n].id = MSM_RPM_ID_EBI1_CLK;
		req[n++].value = 0;
	} else if (q20_fabsleep) {
		if (max < n + 3)
			return -EINVAL;
		req[n].id = MSM_RPM_ID_APPS_FABRIC_CLK;
		req[n++].value = 0;
		req[n].id = MSM_RPM_ID_EBI1_CLK;
		req[n++].value = 0;
		req[n].id = MSM_RPM_ID_SYSTEM_FABRIC_CLK;
		req[n++].value = 0;
	}
	return n;
}

static int __init q20_tzimem_setup(char *p)
{
	if (p && !strcmp(p, "on"))
		q20_tzimem = true;
	return 0;
}
early_param("q20_tzimem", q20_tzimem_setup);
static int __init q20_tzpage_setup(char *p)
{
	if (p && !strcmp(p, "on"))
		q20_tzpage = true;
	return 0;
}
early_param("q20_tzpage", q20_tzpage_setup);

static void __init q20_tzpage_set_stub(void)
{
	void __iomem *d;
	u32 *code;
	u32 wb, instr;
	int i;

	if (!q20_bc_phys_addr)
		return;
	code = (u32 *)(Q20_BC_VIRT_OF(q20_bc_phys_addr) + 0x800);
	for (i = 0; i < ARRAY_SIZE(q20_tz_stub_words); i++)
		code[i] = q20_tz_stub_words[i];
	wmb();

	d = ioremap(Q20_TZDIAG_PHYS, 0x1000);
	if (!d) {
		pr_err("q20: tzpage: ioremap failed\n");
		return;
	}
	wb = q20_bc_phys_addr + 0x800;
	instr = q20_tz_stub_words[0];
	writel(wb, d + Q20_TZDIAG_RECORD + 0x10);
	writel(instr, d + Q20_TZDIAG_RECORD + 0x14);
	wmb();
	pr_info("q20: tzpage: cpu0 wbaddr %08x instr %08x (read back %08x %08x)\n",
		wb, instr, readl(d + Q20_TZDIAG_RECORD + 0x10),
		readl(d + Q20_TZDIAG_RECORD + 0x14));
	iounmap(d);
}

static void __init q20_tzdiag_dump(const char *tag)
{
	void __iomem *d;
	int cpu;

	d = ioremap(Q20_TZDIAG_PHYS, 0x1000);
	if (!d) {
		pr_err("q20: tzdiag %s: ioremap failed\n", tag);
		return;
	}
	pr_info("q20: tzdiag %s: magic %08x version %u cpus %u\n", tag,
		readl(d), readl(d + 4), readl(d + 8));
	for (cpu = 0; cpu < Q20_TZDIAG_CPU_MAX; cpu++) {
		void __iomem *r = d + Q20_TZDIAG_RECORD +
					Q20_TZDIAG_STRIDE * cpu;

		pr_info("q20: tzdiag %s: cpu%d entry %u exit %u pc_in %u pc_out %u wbaddr %08x instr %08x\n",
			tag, cpu, readl(r), readl(r + 4), readl(r + 8),
			readl(r + 0xc), readl(r + 0x10), readl(r + 0x14));
	}
	iounmap(d);
}

/*
 * q20_rpmctl=<n>: write MSM_RPM_ID_RPM_CTL with <n> in the active set before
 * the collapse.  BB10 keeps it at 6 (read from the live RPM request page,
 * hardware id 18); Linux has no other writer for it besides the debug sysfs,
 * so a handshake that depends on it would never see BB10's value.
 * Also log the request, acknowledge and control pages for that resource.
 */
static unsigned int q20_rpmctl;
static int __init q20_rpmctl_setup(char *p)
{
	if (!p || kstrtouint(p, 0, &q20_rpmctl))
		return -EINVAL;
	return 0;
}
early_param("q20_rpmctl", q20_rpmctl_setup);

static unsigned int q20_rpmctlsleep;

/*
 * q20_rpmctlsleep=<n>: the same RPM_CTL word in the RPM sleep set.  BB10's
 * power manager sends a "rpm_batch.send_handshake" before the SPM's RPM
 * handshake and its request page keeps RPM_CTL at 6; the sysfs rpm_ctl
 * writes the active set only.  The no-RPM SPM test showed the TZ/SPM entry
 * works, so the missing handshake is what stalls the normal sequence.
 */
static int __init q20_rpmctlsleep_setup(char *p)
{
	if (!p || kstrtouint(p, 0, &q20_rpmctlsleep))
		return -EINVAL;
	return 0;
}
early_param("q20_rpmctlsleep", q20_rpmctlsleep_setup);

static void __init q20_suspend_rpmctl_log(u32 req, u32 ack, u32 ctl)
{
	pr_info("q20: suspend: RPM_CTL (hw 18) request %#x ack %#x, ctrl 0x400 %#x\n",
		req, ack, ctl);
}

/* ------------------------------------------------------------------ */
/* Survey: read only                                                   */
/* ------------------------------------------------------------------ */
static void __init q20_suspend_survey(void)
{
	void __iomem *rpm = (void __iomem *)MSM_RPM_BASE;
	struct msm_mpm_device_data *mpm = &msm8960_mpm_dev_data;
	u32 major, minor, build;
	int boot_pc, terminate_pc;

	major = readl(rpm + msm8960_rpm_data.target_status[
					MSM_RPM_STATUS_ID_VERSION_MAJOR]);
	minor = readl(rpm + msm8960_rpm_data.target_status[
					MSM_RPM_STATUS_ID_VERSION_MINOR]);
	build = readl(rpm + msm8960_rpm_data.target_status[
					MSM_RPM_STATUS_ID_VERSION_BUILD]);

	pr_info("q20: suspend: survey (read only): rpm fw %u.%u.%u, driver expects %u.%u.%u\n",
		major, minor, build,
		msm8960_rpm_data.ver[0], msm8960_rpm_data.ver[1],
		msm8960_rpm_data.ver[2]);

	pr_info("q20: suspend: mpm req %08x status %08x ipc %08x (bit %#x) irq %u\n",
		readl(mpm->mpm_request_reg_base),
		readl(mpm->mpm_status_reg_base),
		readl(mpm->mpm_apps_ipc_reg), mpm->mpm_apps_ipc_val,
		mpm->mpm_ipc_irq);

	boot_pc = scm_is_call_available(SCM_SVC_BOOT, SCM_BOOT_ADDR);
	terminate_pc = scm_is_call_available(SCM_SVC_BOOT, 0x2);
	pr_info("q20: suspend: scm 0x%08x boot_addr %d terminate_pc %d\n",
		scm_get_version(), boot_pc, terminate_pc);
	pr_info("q20: suspend: boot q20_idle=survey for the SPMs and GPIO 104\n");
}

/* ------------------------------------------------------------------ */
/* Deep init                                                           */
/* ------------------------------------------------------------------ */
static void __init q20_suspend_deep_init(void)
{
	struct msm_pm_platform_data *pc;
	int rc;

	pr_info("q20: suspend: deep init: RPM, SPMs, MPM and TrustZone\n");

	rc = msm_rpm_init(&msm8960_rpm_data);
	if (rc) {
		pr_err("q20: suspend: rpm init failed: %d; suspend stays refused\n",
		       rc);
		return;
	}

	switch (q20_rpm_mem) {
	case 24:
		q20_rpmrs_data.rpmrs_target_id[MSM_RPMRS_ID_VDD_MEM_0] =
			MSM_RPM_ID_PM8921_L24_0;
		q20_rpmrs_data.rpmrs_target_id[MSM_RPMRS_ID_VDD_MEM_1] =
			MSM_RPM_ID_PM8921_L24_1;
		break;
	default:
		q20_rpm_mem = 25;
		q20_rpmrs_data.rpmrs_target_id[MSM_RPMRS_ID_VDD_MEM_0] =
			MSM_RPM_ID_PM8921_L25_0;
		q20_rpmrs_data.rpmrs_target_id[MSM_RPMRS_ID_VDD_MEM_1] =
			MSM_RPM_ID_PM8921_L25_1;
		break;
	}
	pr_info("q20: suspend: VDD_MEM on LDO%d (RPM %d/%d)\n", q20_rpm_mem,
		q20_rpmrs_data.rpmrs_target_id[MSM_RPMRS_ID_VDD_MEM_0],
		q20_rpmrs_data.rpmrs_target_id[MSM_RPMRS_ID_VDD_MEM_1]);

	if (q20_rpm_levels < 1)
		q20_rpm_levels = 1;
	if (q20_rpm_levels > ARRAY_SIZE(q20_rpmrs_levels))
		q20_rpm_levels = ARRAY_SIZE(q20_rpmrs_levels);
	q20_rpmrs_data.num_levels = q20_rpm_levels;
	pr_info("q20: suspend: RPM sleep levels %d of %d\n", q20_rpm_levels,
		(int)ARRAY_SIZE(q20_rpmrs_levels));

	rc = msm_rpmrs_levels_init(&q20_rpmrs_data);
	if (rc) {
		pr_err("q20: suspend: rpm sleep levels failed: %d\n", rc);
		return;
	}

	msm_pm_set_tz_retention_flag(1);

	/*
	 * Point the existing msm_pm_collapse/msm_pm_boot_entry debug counters at
	 * a preserved breadcrumb page so a reset still shows whether the save
	 * and the TZ warm-boot entry ran.
	 */
	if (q20_bc_phys_addr) {
		msm_pc_debug_counters_phys = q20_bc_phys_addr + 0x3f0;
		/*
		 * Q20_BC_VIRT_OF() keeps only bits 12-19 of the physical
		 * address, so the page offset has to be added here; with the
		 * offset inside the macro both counters would land on word 0
		 * and word 1 of the stage-breadcrumb line.
		 */
		msm_pc_debug_counters =
			(void *)(Q20_BC_VIRT_OF(q20_bc_phys_addr) + 0x3f0);
		pr_info("q20: suspend: PC debug counters at phys %#lx virt %p\n",
			msm_pc_debug_counters_phys, msm_pc_debug_counters);
	}

	rc = msm_spm_init(q20_spm_data, ARRAY_SIZE(q20_spm_data));
	if (rc) {
		pr_err("q20: suspend: SPM init failed: %d\n", rc);
		return;
	}

	rc = msm_spm_l2_init(q20_spm_l2_data);
	if (rc) {
		pr_err("q20: suspend: L2 SPM init failed: %d\n", rc);
		return;
	}

	rc = msm_pm_boot_init(&q20_pm_boot_data);
	if (rc) {
		pr_err("q20: suspend: TrustZone boot address refused: %d\n", rc);
		return;
	}

	if (q20_tzdiag)
		q20_tzdiag_dump("boot_init");

	if (q20_tzpage)
		q20_tzpage_set_stub();

	if (q20_rpminv) {
		struct msm_rpm_iv_pair inv[3];

		inv[0].id = MSM_RPM_ID_INVALIDATE_0;
		inv[0].value = 0xfffefcff;
		inv[1].id = MSM_RPM_ID_INVALIDATE_0 + 1;
		inv[1].value = 0xffffffff;
		inv[2].id = MSM_RPM_ID_INVALIDATE_0 + 2;
		inv[2].value = 0xffffffff;
		rc = msm_rpm_set(MSM_RPM_CTX_SET_SLEEP, inv, ARRAY_SIZE(inv));
		pr_info("q20: suspend: RPM sleep invalidation (3 words) rc %d\n",
			rc);
	}

	if (q20_fabsleep) {
		struct msm_rpm_iv_pair req[64];
		int n = 0, i;

		for (i = 0; i < 12; i++) {
			req[n].id = MSM_RPM_ID_APPS_FABRIC_ARB_0 + i;
			req[n++].value = 0;
		}
		for (i = 0; i < 29; i++) {
			req[n].id = MSM_RPM_ID_SYSTEM_FABRIC_ARB_0 + i;
			req[n++].value = 0;
		}
		req[n].id = MSM_RPM_ID_APPS_FABRIC_CLK;
		req[n++].value = 0;
		req[n].id = MSM_RPM_ID_SYSTEM_FABRIC_CLK;
		req[n++].value = 0;
		req[n].id = MSM_RPM_ID_MM_FABRIC_CLK;
		req[n++].value = 0;
		req[n].id = MSM_RPM_ID_EBI1_CLK;
		req[n++].value = 0;
		rc = msm_rpm_set(MSM_RPM_CTX_SET_SLEEP, req, n);
		pr_info("q20: suspend: fabric ARB sleep set (%d words) rc %d\n",
			n, rc);
	}

	if (q20_tzimem && q20_bc_phys_addr) {
		void __iomem *imem = ioremap(0x2a03f000, 0x1000);
		u32 *code = (u32 *)(Q20_BC_VIRT_OF(q20_bc_phys_addr) + 0x800);
		u32 wb = q20_bc_phys_addr + 0x800;
		u32 saved[8];
		int i, rc;

		for (i = 0; i < ARRAY_SIZE(q20_tz_stub_words); i++)
			code[i] = q20_tz_stub_words[i];
		wmb();

		if (!imem) {
			pr_err("q20: tzimem: ioremap failed\n");
			return;
		}
		for (i = 0; i < 8; i++)
			saved[i] = readl(imem + 0xc20 + i * 4);
		writel(0x12345678, imem + 0xcf0);
		wmb();
		pr_info("q20: tzimem: imem %p write/read %08x -> %08x\n",
			imem, 0x12345678, readl(imem + 0xcf0));
		writel(saved[7], imem + 0xcf0);

		writel(0xc, imem + 0xc20);
		writel(0xc, imem + 0xc24);
		writel(1, imem + 0xc28);
		writel(0x401, imem + 0xc2c);
		writel(SCM_FLAG_WARMBOOT_CPU0, imem + 0xc30);
		writel(wb, imem + 0xc34);
		writel(saved[6], imem + 0xc38);
		writel(saved[7], imem + 0xc3c);
		wmb();
		pr_info("q20: tzimem: cmd %08x %08x %08x %08x %08x %08x -> %08x %08x\n",
			readl(imem + 0xc20), readl(imem + 0xc24),
			readl(imem + 0xc28), readl(imem + 0xc2c),
			readl(imem + 0xc30), readl(imem + 0xc34),
			readl(imem + 0xc38), readl(imem + 0xc3c));
		rc = scm_call_cmd_phys(0x2a03fc20);
		pr_info("q20: tzimem: scm_call_cmd_phys rc %d, now %08x %08x\n",
			rc, readl(imem + 0xc2c), readl(imem + 0xc30));
		iounmap(imem);
	}

	if (q20_tzprobe && q20_bc_phys_addr) {
		static const u32 flags[] = {0x04, 0x02, 0x06, 0x01, 0x08, 0x10, 0x40};
		char tag[16];
		int i;

		for (i = 0; i < ARRAY_SIZE(flags); i++) {
			unsigned long addr = q20_bc_phys_addr + 0x900 + i * 0x10;

			rc = scm_set_boot_addr(addr, flags[i]);
			scnprintf(tag, sizeof(tag), "flag %02x", flags[i]);
			pr_info("q20: tzdiag probe: %s -> phys %#lx rc %d\n",
				tag, addr, rc);
			q20_tzdiag_dump(tag);
		}
	}

	/*
	 * board-q20-idle.c marked these unsupported at early_initcall.  Only
	 * CPU0's system-suspend power collapse is enabled here; runtime idle
	 * is left as it was (q20_idle= chooses it).
	 */
	pc = &msm_pm_sleep_modes[MSM_PM_MODE(0,
					     MSM_PM_SLEEP_MODE_POWER_COLLAPSE)];
	pc->idle_supported = 1;
	pc->suspend_supported = 1;
	pc->idle_enabled = (q20_pc_mode == Q20_PC_BOTH ||
			    q20_pc_mode == Q20_PC_IDLE);
	pc->suspend_enabled = (q20_pc_mode == Q20_PC_BOTH ||
			       q20_pc_mode == Q20_PC_SUSPEND);

	if (num_possible_cpus() > 1) {
		struct msm_pm_platform_data *pc1 =
			&msm_pm_sleep_modes[MSM_PM_MODE(1,
					MSM_PM_SLEEP_MODE_POWER_COLLAPSE)];

		pc1->idle_supported = 1;
		pc1->suspend_supported = 1;
		pc1->idle_enabled = 1;
		/*
		 * The dynamic-hotplug die path (msm_pm_cpu_enter_lowpower)
		 * checks the suspend flags, so both sets are enabled.
		 */
		pc1->suspend_enabled = 1;
		pr_info("q20: suspend: CPU1 power collapse enabled (idle and hotplug)\n");
	}

	pr_info("q20: suspend: power collapse idle %d suspend %d (q20_pc=%s)\n",
		pc->idle_enabled, pc->suspend_enabled,
		q20_pc_mode == Q20_PC_BOTH ? "both" :
		q20_pc_mode == Q20_PC_IDLE ? "idle" :
		q20_pc_mode == Q20_PC_SUSPEND ? "suspend" :
		q20_pc_mode == Q20_PC_CPU1 ? "cpu1" : "manual");

	if (q20_rpmctl) {
		struct msm_rpm_iv_pair req;

		req.id = q20_rpmrs_data.rpmrs_target_id[MSM_RPMRS_ID_RPM_CTL];
		req.value = q20_rpmctl;
		rc = msm_rpm_set(MSM_RPM_CTX_SET_0, &req, 1);
		pr_info("q20: suspend: RPM_CTL active set to %#x (rc %d)\n",
			q20_rpmctl, rc);
	}
	if (q20_rpmctlsleep) {
		struct msm_rpm_iv_pair req;

		req.id = q20_rpmrs_data.rpmrs_target_id[MSM_RPMRS_ID_RPM_CTL];
		req.value = q20_rpmctlsleep;
		rc = msm_rpm_set(MSM_RPM_CTX_SET_SLEEP, &req, 1);
		pr_info("q20: suspend: RPM_CTL sleep set to %#x (rc %d)\n",
			q20_rpmctlsleep, rc);
	}
	{
		void __iomem *rpm = (void __iomem *)MSM_RPM_BASE;
		u32 req = readl(rpm + 0x600 + 18 * 4);
		u32 ack = readl(rpm + 0xa00 + 18 * 4);
		u32 ctl = readl(rpm + 0x400);

		q20_suspend_rpmctl_log(req, ack, ctl);
	}

	if (q20_tz_stub && q20_bc_phys_addr) {
		unsigned long phys = q20_bc_phys_addr + 0x800;
		u32 *p = (u32 *)(Q20_BC_VIRT_OF(q20_bc_phys_addr) + 0x800);
		int i;

		for (i = 0; i < ARRAY_SIZE(q20_tz_stub_words); i++)
			p[i] = q20_tz_stub_words[i];
		wmb();
		rc = scm_set_boot_addr(phys, SCM_FLAG_WARMBOOT_CPU0);
		pr_info("q20: suspend: TZ warm-boot stub at phys %#lx, scm %d\n",
			phys, rc);
	}

	if (q20_wake_mpm) {
		msm_mpm_enable_pin(Q20_WAKE_MPM_PIN, 1);
		msm_mpm_set_pin_wake(Q20_WAKE_MPM_PIN, 1);
		pr_info("q20: suspend: MPM pin %d armed for idle and suspend (GPIO 104, PMIC IRQ)\n",
			Q20_WAKE_MPM_PIN);
	}

	q20_suspend_ready = true;
	pr_info("q20: suspend: deep ready (CPU0 idle and suspend power collapse); set sleep_time_override and write mem to /sys/power/state\n");
}

/*
 * The RPM levels become available in the reference code through the CPU1
 * hotplug callback.  The Q20 test parks CPU1 (q20_smp=off), so that callback
 * never runs; update them after all initcalls, before the initramfs can write
 * mem.
 */
static int __init q20_suspend_levels_init(void)
{
	if (!machine_is_bb_classic() || !q20_suspend_deep || !q20_suspend_ready)
		return 0;
	msm_rpmrs_levels_update();
	msm_rpmrs_pxo_low_power();
	msm_rpmrs_buffer_vdd();
	msm_rpmrs_levels_update();
	msm_rpmrs_levels_dump();
	pr_info("q20: suspend: RPM levels updated for the parked CPU1\n");
	return 0;
}
late_initcall(q20_suspend_levels_init);

void __init q20_suspend_init(void)
{
	if (!machine_is_bb_classic())
		return;

	if (q20_suspend_mode == Q20_SUSPEND_SURVEY)
		q20_suspend_survey();
	else if (q20_suspend_mode == Q20_SUSPEND_DEEP)
		q20_suspend_deep_init();
}
