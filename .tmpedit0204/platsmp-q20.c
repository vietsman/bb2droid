// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright The bb2droid Authors
 *
 * The pen release code follows arch/arm/mach-msm/platsmp.c:
 *  Copyright (C) 2002 ARM Ltd.
 *  All Rights Reserved
 *  Copyright (c) 2010-2012, The Linux Foundation. All rights reserved.
 */
/*
 * BlackBerry Classic (Q20): the second core (CONFIG_Q20_SMP).
 *
 * Built in place of platsmp.c (see the Makefile).  platsmp.c starts CPU1 the
 * way a boot loader's kernel does: a TrustZone call that registers the cold
 * boot address (SCM 0x401), the SAW2 rail word, the Krait ACC reset sequence,
 * then a pen.  None of that is used here, and none of it would stand on
 * anything: the address TrustZone holds is BB10's, the SPM and clock drivers
 * are not running, and the core is not in reset.
 *
 * On this board CPU1 was never switched off.  The loader moved it,
 * before CPU0 left QNX, into a stub in the "park page" (a page of BB10's
 * preserved memory outside every bank Linux is given; q20_park=<address> on
 * the command line, the same word board-q20-tzwdt.c uses).  It sits there
 * with the MMU and the data cache off, A and I masked, and looks at one word
 * each time a wfe returns.  Letting it go is: write the physical address of
 * the entry code to that word, dsb, sev (the loader's release protocol).  No
 * TrustZone call, no SAW, no ACC, no clock or rail is touched: both cores
 * run on what BB10 left.
 *
 *   q20_smp=off      (default) CPU1 is not a possible CPU.  Same as before.
 *   q20_smp=manual   CPU1 is possible and present but not started at boot:
 *                    echo 1 > /sys/devices/system/cpu/cpu1/online
 *   q20_smp=boot     CPU1 is started by smp_init().
 *   nosmp, maxcpus=0 as ever: CPU1 is not present, whatever q20_smp= says.
 *
 * A failure leaves CPU0 running on its own.  Every step CPU1 reaches is a
 * stage word in the park page (platsmp-q20.h), written from the first
 * instruction on, so CPU0 can say how far it came; the page survives a reset
 * and can be read from BB10 as well.  /proc/q20_smp shows all of it.
 *
 * What is not supported: taking CPU1 offline again.  There is no way back
 * into the stub and no power collapse (hotplug.c would call the SPM driver).
 * CPU_DOWN_PREPARE for CPU1 is refused.
 */
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/cpu.h>
#include <linux/cpumask.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/math64.h>
#include <linux/notifier.h>
#include <linux/proc_fs.h>
#include <linux/sched.h>
#include <linux/seq_file.h>
#include <linux/smp.h>
#include <linux/spinlock.h>
#include <linux/string.h>

#include <asm/cacheflush.h>
#include <asm/cputype.h>
#include <asm/delay.h>
#include <asm/hardware/gic.h>
#include <asm/mach-types.h>
#include <asm/smp_plat.h>
#include <asm/cp15.h>

#include <mach/msm_iomap.h>
#include <mach/socinfo.h>

#include "pm.h"
#include "platsmp-q20.h"

extern void q20_secondary_entry(void);

/* Read by headsmp-q20.S with the data cache off: flush after every write. */
struct q20_smp_boot_words {
	u32 trace_pa;
	u32 go;
};
struct q20_smp_boot_words q20_smp_boot __cacheline_aligned = { 0, 0 };

/* hotplug.c wants this; nothing here waits on it but boot_secondary(). */
volatile int pen_release = -1;

enum { Q20_SMP_OFF, Q20_SMP_MANUAL, Q20_SMP_BOOT, Q20_SMP_HOTPLUG };
static int q20_smp_mode = Q20_SMP_OFF;
static unsigned long q20_smp_park_pa;
static bool q20_smp_park_given;
static void __iomem *q20_smp_park;	/* the whole page, mapped */
static const char *q20_smp_why_not = "q20_smp=off";

/* Set once CPU1 has left a place it could be found in again. */
static bool q20_smp_lost;
static bool q20_smp_refused;
static unsigned int q20_smp_attempts;
static u32 q20_smp_looks_before, q20_smp_looks_after;
static u64 q20_smp_speed_ns[2];
static u32 q20_smp_entry_pa;	/* q20_secondary_entry, physical */

static DEFINE_SPINLOCK(boot_lock);

static int __init q20_smp_setup(char *p)
{
	if (!p)
		return -EINVAL;
	if (!strcmp(p, "off"))
		q20_smp_mode = Q20_SMP_OFF;
	else if (!strcmp(p, "manual") || !strcmp(p, "on"))
		q20_smp_mode = Q20_SMP_MANUAL;
	else if (!strcmp(p, "boot"))
		q20_smp_mode = Q20_SMP_BOOT;
	else if (!strcmp(p, "hotplug"))
		q20_smp_mode = Q20_SMP_HOTPLUG;
	else
		return -EINVAL;
	return 0;
}
early_param("q20_smp", q20_smp_setup);

/* board-q20-tzwdt.c parses the same word for itself. */
static int __init q20_smp_park_setup(char *p)
{
	if (!p || kstrtoul(p, 0, &q20_smp_park_pa))
		return -EINVAL;
	q20_smp_park_given = true;
	return 0;
}
early_param("q20_park", q20_smp_park_setup);

static inline u32 q20_park_rd(unsigned int off)
{
	return readl_relaxed(q20_smp_park + off);
}

static inline u32 q20_trace_rd(unsigned int off)
{
	return readl_relaxed(q20_smp_park + Q20S_OFFSET + off);
}

static inline void q20_trace_wr(unsigned int off, u32 v)
{
	writel_relaxed(v, q20_smp_park + Q20S_OFFSET + off);
}

/* Stages CPU1 writes once it runs with the MMU on. */
static void q20_smp_stage(u32 stage)
{
	if (q20_smp_park) {
		q20_trace_wr(Q20S_STAGE, stage);
		mb();
	}
}

static void q20_smp_flush_boot_words(void)
{
	smp_wmb();
	__cpuc_flush_dcache_area((void *)&q20_smp_boot, sizeof(q20_smp_boot));
	outer_clean_range(__pa(&q20_smp_boot), __pa(&q20_smp_boot + 1));
}

static void __cpuinit write_pen_release(int val)
{
	pen_release = val;
	smp_wmb();
	__cpuc_flush_dcache_area((void *)&pen_release, sizeof(pen_release));
	outer_clean_range(__pa(&pen_release), __pa(&pen_release + 1));
}

/* ------------------------------------------------------------------ */
/* CPU1 side                                                           */
/* ------------------------------------------------------------------ */
/*
 * The GIC CPU interface of this core is as QNX left it, and the core sat
 * masked through the handoff: an SGI QNX sent it then may still be pending.
 * Linux would take SGI 6 for IPI_CPU_STOP.  With the interface set up and
 * interrupts still masked in the CPSR: clear what is pending of the banked
 * PPIs (all disabled by gic_cpu_init) and acknowledge and end whatever the
 * interface still presents.  Nobody sends this CPU a Linux IPI before it is
 * online.
 */
static noinline void __cpuinit q20_smp_drain_gic(void)
{
	void __iomem *dist = MSM_QGIC_DIST_BASE;
	void __iomem *cpu_base = MSM_QGIC_CPU_BASE;
	u32 iar, n = 0, first = 0xffffffff;

	writel_relaxed(0xffff0000, dist + GIC_DIST_PENDING_CLEAR);
	mb();
	while (n < 64) {
		iar = readl_relaxed(cpu_base + GIC_CPU_INTACK);
		if ((iar & 0x3ff) >= 1020)
			break;
		if (!n)
			first = iar;
		writel_relaxed(iar, cpu_base + GIC_CPU_EOI);
		mb();
		n++;
	}
	q20_trace_wr(Q20S_DRAINED, n);
	q20_trace_wr(Q20S_DRAIN_FIRST, first);
}

void __cpuinit platform_secondary_init(unsigned int cpu)
{
	q20_smp_stage(Q20S_ST_C);

	/* First call per CPU: only marks it and sets up a completion. */
	WARN_ON(msm_platform_secondary_init(cpu));

	gic_secondary_init(0);
	q20_smp_stage(Q20S_ST_GIC);

	q20_smp_drain_gic();
	q20_smp_stage(Q20S_ST_DRAINED);

	write_pen_release(-1);

	/* Synchronise with the boot thread. */
	spin_lock(&boot_lock);
	spin_unlock(&boot_lock);
	q20_smp_stage(Q20S_ST_SYNCED);
}

/* ------------------------------------------------------------------ */
/* CPU0 side                                                           */
/* ------------------------------------------------------------------ */
static void q20_smp_log_park(const char *what)
{
	pr_info("q20: smp: %s: park page 0x%08lx magic 0x%08x version 0x%08x release 0x%08x state 0x%08x looks %u taken 0x%08x sctlr 0x%08x mpidr 0x%08x mode %u\n",
		what, q20_smp_park_pa, q20_park_rd(Q20K_MAGIC),
		q20_park_rd(Q20K_VERSION), q20_park_rd(Q20K_RELEASE),
		q20_park_rd(Q20K_STATE), q20_park_rd(Q20K_LOOKS),
		q20_park_rd(Q20K_TAKEN), q20_park_rd(Q20K_SCTLR),
		q20_park_rd(Q20K_MPIDR), q20_park_rd(Q20K_MODE));
}

static void q20_smp_log_trace(const char *what)
{
	pr_info("q20: smp: %s: stage 0x%02x cpsr 0x%08x sctlr 0x%08x mpidr 0x%08x r7 0x%08x r0 0x%08x actlr 0x%08x ttbcr 0x%x gicc_ctlr 0x%x gicc_pmr 0x%x pen looks %u drained %u first 0x%x\n",
		what, q20_trace_rd(Q20S_STAGE), q20_trace_rd(Q20S_CPSR),
		q20_trace_rd(Q20S_SCTLR), q20_trace_rd(Q20S_MPIDR),
		q20_trace_rd(Q20S_R7), q20_trace_rd(Q20S_R0),
		q20_trace_rd(Q20S_ACTLR), q20_trace_rd(Q20S_TTBCR),
		q20_trace_rd(Q20S_GICC_CTLR), q20_trace_rd(Q20S_GICC_PMR),
		q20_trace_rd(Q20S_PEN_LOOKS), q20_trace_rd(Q20S_DRAINED),
		q20_trace_rd(Q20S_DRAIN_FIRST));
}

/*
 * Is CPU1 in the stub, going round its loop?  Nothing is written.  The stub
 * counts every look at the release word; a sev makes it look once more.
 */
static int __cpuinit q20_smp_stub_alive(void)
{
	u32 magic = q20_park_rd(Q20K_MAGIC), state = q20_park_rd(Q20K_STATE);
	u32 sctlr = q20_park_rd(Q20K_SCTLR), mpidr = q20_park_rd(Q20K_MPIDR);
	u32 release = q20_park_rd(Q20K_RELEASE);
	u32 entry = q20_smp_entry_pa;
	int i;

	if (magic != Q20K_MAGIC_VALUE || state != Q20K_PARKED) {
		pr_err("q20: smp: the park page does not say that CPU1 is parked\n");
		return -ENODEV;
	}
	if ((mpidr & 0xff) != 1 || (sctlr & (CR_M | CR_C))) {
		pr_err("q20: smp: the stub was not entered by core 1 with the MMU and the data cache off\n");
		return -ENODEV;
	}
	if (release && release != entry) {
		pr_err("q20: smp: the release word is already 0x%08x, not written by this kernel\n",
		       release);
		return -ENODEV;
	}
	if (q20_park_rd(Q20K_CAP)) {
		pr_err("q20: smp: the stub was written for a rehearsal (it leaves by itself)\n");
		return -ENODEV;
	}

	q20_smp_looks_before = q20_park_rd(Q20K_LOOKS);
	for (i = 0; i < 100; i++) {
		dsb_sev();
		udelay(200);
		q20_smp_looks_after = q20_park_rd(Q20K_LOOKS);
		if (q20_smp_looks_after != q20_smp_looks_before)
			return 0;
	}
	pr_err("q20: smp: CPU1 is not going round the stub's loop (looks %u for 20 ms of sev)\n",
	       q20_smp_looks_before);
	return -ENODEV;
}

/* Wait for a stage word; 0 when it was seen. */
static int __cpuinit q20_smp_wait_stage(u32 want, unsigned int ms)
{
	unsigned long timeout = jiffies + msecs_to_jiffies(ms) + 1;

	do {
		if (q20_trace_rd(Q20S_STAGE) == want)
			return 0;
		dsb_sev();
		udelay(50);
	} while (time_before(jiffies, timeout));
	return q20_trace_rd(Q20S_STAGE) == want ? 0 : -ETIMEDOUT;
}

/* From the stub into the pen of headsmp-q20.S. */
static noinline int __cpuinit q20_smp_release(void)
{
	u32 entry = q20_smp_entry_pa;
	u32 state, stage;
	int ret;

	ret = q20_smp_stub_alive();
	if (ret) {
		q20_smp_log_park("not released");
		return ret;
	}
	pr_info("q20: smp: CPU1 is in the stub (looks %u -> %u); releasing it to 0x%08x\n",
		q20_smp_looks_before, q20_smp_looks_after, entry);

	if (q20_park_rd(Q20K_RELEASE) != entry) {
		memset_io(q20_smp_park + Q20S_OFFSET, 0, Q20S_BYTES);
		q20_trace_wr(Q20S_MAGIC, Q20S_MAGIC_VALUE);
		mb();
		q20_smp_boot.trace_pa = q20_smp_park_pa + Q20S_OFFSET;
		q20_smp_boot.go = 0;
		q20_smp_flush_boot_words();

		writel_relaxed(entry, q20_smp_park + Q20K_RELEASE);
		mb();
	}
	q20_trace_wr(Q20S_ATTEMPT, q20_smp_attempts);
	mb();
	dsb_sev();

	ret = q20_smp_wait_stage(Q20S_ST_PEN, 500);
	if (!ret)
		return 0;

	state = q20_park_rd(Q20K_STATE);
	stage = q20_trace_rd(Q20S_STAGE);
	q20_smp_log_park("no pen");
	q20_smp_log_trace("no pen");
	if (state == Q20K_PARKED && stage == Q20S_ST_NONE) {
		/*
		 * The stub has not looked yet, or wfe does not return.  The
		 * release word stays: should the core come later it finds
		 * the pen shut and waits there.  Trying again is allowed.
		 */
		pr_err("q20: smp: CPU1 did not leave the stub within 500 ms (it is still parked)\n");
		return -ETIMEDOUT;
	}
	if (stage == Q20S_ST_WRONG_CORE) {
		pr_err("q20: smp: the core that came is not core 1; it stays in the entry code\n");
		q20_smp_refused = true;
		return -ENODEV;
	}
	pr_crit("q20: smp: CPU1 left the stub (state 0x%08x) and stopped at stage 0x%02x: LOST, no further attempt\n",
		state, stage);
	q20_smp_lost = true;
	return -EIO;
}

/*
 * CPU1 was booted through the loader's park stub earlier and has since
 * power-collapsed through TrustZone (hotplug).  Its warm-boot vector is
 * msm_secondary_startup, not the park stub: when TrustZone wakes it, it
 * waits in the holding pen for pen_release.  Release it the way the stock
 * MSM SMP code does, with a soft interrupt to wake the core, and never
 * touch the park page again.
 */
static noinline int __cpuinit q20_smp_warm_release(unsigned int cpu)
{
	unsigned long timeout;
	int ret = 0;

	pr_info("q20: smp: CPU1 was booted before; releasing its TrustZone warm-boot holding pen\n");
	spin_lock(&boot_lock);
	write_pen_release(cpu_logical_map(cpu));
	gic_raise_softirq(cpumask_of(cpu), 1);
	timeout = jiffies + (1 * HZ);
	while (time_before(jiffies, timeout)) {
		smp_rmb();
		if (pen_release == -1)
			break;
		dsb_sev();
		udelay(10);
	}
	spin_unlock(&boot_lock);

	if (pen_release != -1) {
		q20_smp_lost = true;
		write_pen_release(-1);
		q20_smp_log_trace("warm no answer");
		pr_crit("q20: smp: CPU1 did not reach platform_secondary_init from its warm-boot vector within 1 s (stage 0x%02x): LOST, CPU0 goes on alone\n",
			q20_trace_rd(Q20S_STAGE));
		ret = -ENOSYS;
	} else {
		pr_info("q20: smp: CPU1 answered its warm release (stage 0x%02x)\n",
			q20_trace_rd(Q20S_STAGE));
	}
	return ret;
}

int __cpuinit boot_secondary(unsigned int cpu, struct task_struct *idle)
{
	unsigned long timeout;
	u32 stage, cpsr, sctlr, mpidr;
	int ret;

	if (cpu != 1 || !q20_smp_park)
		return -ENODEV;
	if (q20_smp_lost || q20_smp_refused) {
		pr_err("q20: smp: CPU1 was %s in an earlier attempt; not trying again\n",
		       q20_smp_lost ? "lost" : "refused");
		return -EIO;
	}
	q20_smp_attempts++;

	/* Both cores run on the clock BB10 left: no second calibration. */
	preset_lpj = loops_per_jiffy;

	stage = q20_trace_rd(Q20S_MAGIC) == Q20S_MAGIC_VALUE ?
		q20_trace_rd(Q20S_STAGE) : Q20S_ST_NONE;
	if (q20_park_rd(Q20K_STATE) == Q20K_RELEASED &&
	    stage >= Q20S_ST_ONLINE)
		return q20_smp_warm_release(cpu);
	if (stage != Q20S_ST_PEN) {
		ret = q20_smp_release();
		if (ret)
			return ret;
	}

	/* In the pen.  Look at the core before it gets a stack. */
	cpsr = q20_trace_rd(Q20S_CPSR);
	sctlr = q20_trace_rd(Q20S_SCTLR);
	mpidr = q20_trace_rd(Q20S_MPIDR);
	q20_smp_log_trace("in the pen");
	if ((mpidr & 0xff) != 1 || (sctlr & (CR_M | CR_C)) ||
	    (cpsr & MODE_MASK) == USR_MODE) {
		pr_err("q20: smp: CPU1 is not in the state the entry code expects; it stays in the pen\n");
		q20_smp_refused = true;
		return -EIO;
	}

	spin_lock(&boot_lock);
	write_pen_release(cpu_logical_map(cpu));
	q20_smp_boot.go = Q20B_GO_WORD;
	q20_smp_flush_boot_words();
	dsb_sev();

	timeout = jiffies + (1 * HZ);
	while (time_before(jiffies, timeout)) {
		smp_rmb();
		if (pen_release == -1)
			break;
		dsb_sev();
		udelay(10);
	}
	spin_unlock(&boot_lock);

	if (pen_release != -1) {
		/* It has the stack and the page tables: it cannot be recalled. */
		q20_smp_lost = true;
		write_pen_release(-1);
		q20_smp_log_trace("no answer");
		pr_crit("q20: smp: CPU1 left the pen and did not reach platform_secondary_init within 1 s (stage 0x%02x): LOST, CPU0 goes on alone\n",
			q20_trace_rd(Q20S_STAGE));
		return -ENOSYS;
	}
	return 0;
}

/* noinline: a build check looks for the window constants in a q20_ function. */
static noinline bool __init q20_smp_park_ok(unsigned long pa)
{
	return !(pa & ~PAGE_MASK) && pa >= CONFIG_Q20_TRACE_WINDOW_START &&
	       pa + PAGE_SIZE <= CONFIG_Q20_TRACE_WINDOW_END &&
	       !pfn_valid(__phys_to_pfn(pa));
}

void __init smp_init_cpus(void)
{
	set_cpu_possible(0, true);

	if (q20_smp_mode == Q20_SMP_OFF)
		q20_smp_why_not = "q20_smp=off (default)";
	else if (!q20_smp_park_given)
		q20_smp_why_not = "no q20_park= on the command line";
	else if (!q20_smp_park_ok(q20_smp_park_pa))
		q20_smp_why_not = "q20_park= is not a page of the trace window outside the kernel's memory";
	else if (get_core_count() < 2 || nr_cpu_ids < 2)
		q20_smp_why_not = "one core";
	else {
		q20_smp_why_not = NULL;
		set_cpu_possible(1, true);
	}
	if (q20_smp_why_not)
		pr_info("q20: smp: CPU1 stays parked: %s\n", q20_smp_why_not);

	set_smp_cross_call(gic_raise_softirq);
}

/* Only called with more than one possible CPU and max_cpus != 0. */
void __init platform_smp_prepare_cpus(unsigned int max_cpus)
{
	q20_smp_park = ioremap(q20_smp_park_pa, PAGE_SIZE);
	if (!q20_smp_park) {
		q20_smp_why_not = "cannot map the park page";
		pr_err("q20: smp: %s 0x%08lx: CPU1 stays parked\n",
		       q20_smp_why_not, q20_smp_park_pa);
		set_cpu_present(1, false);
		return;
	}
	q20_smp_entry_pa = virt_to_phys(q20_secondary_entry);
	q20_smp_log_park("found");
	if (q20_smp_mode == Q20_SMP_MANUAL) {
		/* smp_init() starts nothing; cpu_up(1) works later. */
		setup_max_cpus = 1;
		pr_info("q20: smp: manual: CPU1 is started by writing 1 to /sys/devices/system/cpu/cpu1/online\n");
	} else {
		pr_info("q20: smp: boot: CPU1 is started by smp_init()\n");
	}
}

/* ------------------------------------------------------------------ */
/* Notifier, speed check, /proc/q20_smp                                */
/* ------------------------------------------------------------------ */
/* How long the calibrated delay loop of one jiffy takes on this core. */
static void q20_smp_speed_fn(void *p)
{
	u64 *ns = p, t;
	unsigned long flags;

	local_irq_save(flags);
	t = sched_clock();
	__delay(loops_per_jiffy);
	*ns = sched_clock() - t;
	local_irq_restore(flags);
}

/*
 * Sent to CPU1 without waiting: a CPU1 that is online but never enables
 * its interrupts must not take the thread on CPU0 with it.
 */
static void q20_smp_ipi_fn(void *p)
{
	q20_smp_speed_fn(&q20_smp_speed_ns[1]);
	q20_smp_stage(Q20S_ST_IPI);
	pr_info("q20: smp: CPU1 answered a function call IPI.  One jiffy of the delay loop took %llu us on CPU0 and %llu us on CPU1 (nominal %u)\n",
		(unsigned long long)div_u64(q20_smp_speed_ns[0], 1000),
		(unsigned long long)div_u64(q20_smp_speed_ns[1], 1000),
		(unsigned int)(USEC_PER_SEC / HZ));
}

static int __cpuinit q20_smp_cpu_event(struct notifier_block *nb,
				       unsigned long action, void *hcpu)
{
	unsigned int cpu = (unsigned long)hcpu;

	if (cpu != 1)
		return NOTIFY_OK;

	switch (action & ~CPU_TASKS_FROZEN) {
	case CPU_STARTING:
		q20_smp_stage(Q20S_ST_STARTING);
		break;
	case CPU_ONLINE:
		q20_smp_stage(Q20S_ST_ONLINE);
		q20_smp_log_trace("online");
		pr_info("q20: smp: CPU1 is online (attempt %u)\n",
			q20_smp_attempts);
		smp_call_function_single(0, q20_smp_speed_fn,
					 &q20_smp_speed_ns[0], 1);
		smp_call_function_single(1, q20_smp_ipi_fn, NULL, 0);
		break;
	case CPU_UP_CANCELED:
		if (q20_smp_park &&
		    q20_trace_rd(Q20S_MAGIC) == Q20S_MAGIC_VALUE &&
		    q20_trace_rd(Q20S_STAGE) >= Q20S_ST_GO) {
			q20_smp_lost = true;
			q20_smp_log_trace("canceled");
			pr_crit("q20: smp: CPU1 was let out of the pen and did not come online: LOST, CPU0 goes on alone\n");
		}
		break;
	case CPU_DOWN_PREPARE:
		if (q20_smp_mode == Q20_SMP_HOTPLUG) {
			pr_warn("q20: smp: test: letting CPU1 go offline through the TZ power-collapse path\n");
			return NOTIFY_OK;
		}
		pr_warn("q20: smp: CPU1 cannot be taken offline on this board\n");
		return notifier_from_errno(-EPERM);
	}
	return NOTIFY_OK;
}

static struct notifier_block __refdata q20_smp_cpu_nb = {
	.notifier_call = q20_smp_cpu_event,
	.priority = INT_MAX,
};

static int q20_smp_proc_show(struct seq_file *m, void *v)
{
	static const char * const modes[] = { "off", "manual", "boot", "hotplug" };

	seq_printf(m, "mode %s\n", modes[q20_smp_mode]);
	seq_printf(m, "cpu1 possible %d present %d online %d\n",
		   cpu_possible(1), cpu_present(1), cpu_online(1));
	if (q20_smp_why_not)
		seq_printf(m, "parked because: %s\n", q20_smp_why_not);
	seq_printf(m, "attempts %u lost %d refused %d\n", q20_smp_attempts,
		   q20_smp_lost, q20_smp_refused);
	seq_printf(m, "entry 0x%08lx\n",
		   (unsigned long)q20_smp_entry_pa);
	if (!q20_smp_park)
		return 0;
	seq_printf(m, "park 0x%08lx magic 0x%08x version 0x%08x release 0x%08x state 0x%08x looks %u taken 0x%08x sctlr 0x%08x mpidr 0x%08x mode %u\n",
		   q20_smp_park_pa, q20_park_rd(Q20K_MAGIC),
		   q20_park_rd(Q20K_VERSION), q20_park_rd(Q20K_RELEASE),
		   q20_park_rd(Q20K_STATE), q20_park_rd(Q20K_LOOKS),
		   q20_park_rd(Q20K_TAKEN), q20_park_rd(Q20K_SCTLR),
		   q20_park_rd(Q20K_MPIDR), q20_park_rd(Q20K_MODE));
	seq_printf(m, "trace magic 0x%08x stage 0x%02x cpsr 0x%08x sctlr 0x%08x mpidr 0x%08x r7 0x%08x r0 0x%08x actlr 0x%08x ttbcr 0x%x gicc_ctlr 0x%x gicc_pmr 0x%x pen_looks %u attempt %u drained %u first 0x%x\n",
		   q20_trace_rd(Q20S_MAGIC), q20_trace_rd(Q20S_STAGE),
		   q20_trace_rd(Q20S_CPSR), q20_trace_rd(Q20S_SCTLR),
		   q20_trace_rd(Q20S_MPIDR), q20_trace_rd(Q20S_R7),
		   q20_trace_rd(Q20S_R0), q20_trace_rd(Q20S_ACTLR),
		   q20_trace_rd(Q20S_TTBCR), q20_trace_rd(Q20S_GICC_CTLR),
		   q20_trace_rd(Q20S_GICC_PMR), q20_trace_rd(Q20S_PEN_LOOKS),
		   q20_trace_rd(Q20S_ATTEMPT), q20_trace_rd(Q20S_DRAINED),
		   q20_trace_rd(Q20S_DRAIN_FIRST));
	seq_printf(m, "stub looks before the release %u -> %u\n",
		   q20_smp_looks_before, q20_smp_looks_after);
	seq_printf(m, "delay loop of one jiffy: cpu0 %llu us cpu1 %llu us\n",
		   (unsigned long long)div_u64(q20_smp_speed_ns[0], 1000),
		   (unsigned long long)div_u64(q20_smp_speed_ns[1], 1000));
	return 0;
}

static int q20_smp_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, q20_smp_proc_show, NULL);
}

static const struct file_operations q20_smp_proc_fops = {
	.open = q20_smp_proc_open,
	.read = seq_read,
	.llseek = seq_lseek,
	.release = single_release,
};

static int __init q20_smp_late_init(void)
{
	if (!machine_is_bb_classic())
		return 0;
	register_cpu_notifier(&q20_smp_cpu_nb);
	proc_create("q20_smp", S_IRUGO, NULL, &q20_smp_proc_fops);
	return 0;
}
early_initcall(q20_smp_late_init);
