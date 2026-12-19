/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
/*
 * q20pmd - the BB10 power manager port for Android.
 *
 * Runs the LPR engine over the extracted BB10 mode table.  By default it
 * is a dry run: SPM register writes go to a shadow block and every
 * platform call that needs the kernel is logged.  With --apply the SPM
 * blocks are mapped from /dev/mem and the register writes are real.
 */
#include <q20pm/actions.h>
#include <q20pm/bb10_build.h>
#include <q20pm/hal_spm.h>
#include <q20pm/platform.h>
#include <q20pm/sleep.h>
#include <q20pm/solver.h>

#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* SPM/SAW blocks of the Q20, from the kernel's q20_rails.h and
 * board-q20-cpufreq.c: SAW2 CPU0 0x02089000, CPU1 0x02099000.  The L2
 * block has no established address yet, so it must be given for a real
 * run. */
#define Q20PMD_SAW0 0x02089000u
#define Q20PMD_SAW1 0x02099000u

struct q20pmd {
	struct q20pm_bb10 bb;
	struct q20pm_actions actions;
	struct q20pm_sleep sleep;
	struct q20pm_spm spm[3];
	struct q20pm_mmio mmio[3];
	int mapped[3];
	uint32_t shadow[3][0x100 / 4];
	uint32_t deadline[2];
	int verbose;
	int apply;
};

static struct q20pmd *instance;
static volatile sig_atomic_t stop;

static void on_signal(int signal_number)
{
	(void)signal_number;
	stop = 1;
}

static void log_message(int level, const char *message)
{
	fprintf(stderr, "q20pmd[%d]: %s\n", level, message);
}

static void spm_set_low_power_mode(uint32_t lpm, uint32_t core)
{
	if (core < 3)
		q20pm_spm_set_low_power_mode(&instance->spm[core], core, lpm);
}

static void spm_enable(uint32_t core, uint32_t enable)
{
	if (core < 3)
		q20pm_spm_enable(&instance->spm[core], enable);
}

static void spm_set_rpm_bypass(uint32_t core, uint32_t mode)
{
	(void)core;
	(void)mode;
	log_message(1, "spm_set_rpm_bypass: needs the SPM bypass register mapping");
}

static void rpm_begin(void)
{
	log_message(1, "rpmsleep_begin: needs the kernel RPM interface");
}

static void rpm_end(void)
{
	log_message(1, "rpmsleep_end: needs the kernel RPM interface");
}

static void rpm_trigger(uint32_t relative)
{
	(void)relative;
	log_message(1, "rpmsleep_set_timed_trigger: needs the kernel RPM interface");
}

static void rpm_put(uint32_t resource, uint32_t size, const void *data)
{
	(void)resource;
	(void)size;
	(void)data;
	log_message(1, "rpmsleep_put_sleep: needs the kernel RPM interface");
}

static void apps_shutdown(uint32_t cpu, uint32_t mode)
{
	(void)cpu;
	(void)mode;
	log_message(1, "apps_shutdown: needs the kernel idle callout");
}

static void tsens_disable(void)
{
	log_message(1, "tsens_disable: needs the TSENS mapping");
}

static void tsens_enable(void)
{
	log_message(1, "tsens_enable: needs the TSENS mapping");
}

static const struct q20pm_action_ops action_ops = {
	.rpmsleep_begin = rpm_begin,
	.rpmsleep_put_sleep = rpm_put,
	.rpmsleep_end = rpm_end,
	.rpmsleep_set_timed_trigger = rpm_trigger,
	.spm_set_low_power_mode = spm_set_low_power_mode,
	.spm_enable = spm_enable,
	.spm_set_rpm_bypass = spm_set_rpm_bypass,
	.apps_shutdown = apps_shutdown,
	.tsens_disable = tsens_disable,
	.tsens_enable = tsens_enable,
	.timetick = q20pm_android_timetick,
};

static uint32_t query_wakeup(unsigned int id)
{
	(void)id;
	return 0;
}

static uint32_t query_min_duration(void)
{
	return 0;
}

static uint32_t query_lpr_latency(void)
{
	return 0;
}

static bool interrupt_pending(void)
{
	return false;
}

static void swfi(void)
{
	apps_shutdown(1, 0);
}

static const struct q20pm_sleep_ops sleep_ops = {
	.timetick = q20pm_android_timetick,
	.query_wakeup = query_wakeup,
	.query_min_duration = query_min_duration,
	.query_lpr_latency = query_lpr_latency,
	.interrupt_pending = interrupt_pending,
	.swfi = swfi,
	.log = log_message,
};

static void usage(const char *name)
{
	fprintf(stderr,
		"usage: %s [options]\n"
		"  -d MS       planned sleep duration (default 100)\n"
		"  -n COUNT    sleep attempts (default 1)\n"
		"  -0 ADDR     SPM block of core 0 (default 0x%08x)\n"
		"  -1 ADDR     SPM block of core 1 (default 0x%08x)\n"
		"  -2 ADDR     SPM block of the L2 (none by default)\n"
		"  -a          apply: map /dev/mem and write real registers\n"
		"  -v          verbose\n",
		name, Q20PMD_SAW0, Q20PMD_SAW1);
}

int main(int argc, char **argv)
{
	struct q20pmd daemon;
	uint32_t duration_ms = 100;
	unsigned int count = 1;
	uintptr_t addresses[3] = { Q20PMD_SAW0, Q20PMD_SAW1, 0 };
	int option;
	unsigned int i;
	unsigned int cycle;

	memset(&daemon, 0, sizeof(daemon));
	instance = &daemon;
	while ((option = getopt(argc, argv, "d:n:0:1:2:avh")) != -1) {
		switch (option) {
		case 'd': duration_ms = (uint32_t)strtoul(optarg, NULL, 0); break;
		case 'n': count = (unsigned int)strtoul(optarg, NULL, 0); break;
		case '0': addresses[0] = (uintptr_t)strtoul(optarg, NULL, 0); break;
		case '1': addresses[1] = (uintptr_t)strtoul(optarg, NULL, 0); break;
		case '2': addresses[2] = (uintptr_t)strtoul(optarg, NULL, 0); break;
		case 'a': daemon.apply = 1; break;
		case 'v': daemon.verbose = 1; break;
		default: usage(argv[0]); return EXIT_FAILURE;
		}
	}

	for (i = 0; i < 3; i++) {
		if (daemon.apply && addresses[i] != 0) {
			if (q20pm_mmio_open(&daemon.mmio[i], "/dev/mem", addresses[i], 0x100) != 0) {
				fprintf(stderr, "q20pmd: cannot map SPM block %u at 0x%lx: %s\n",
					i, (unsigned long)addresses[i], strerror(errno));
				return EXIT_FAILURE;
			}
			q20pm_spm_init(&daemon.spm[i], daemon.mmio[i].base);
			daemon.mapped[i] = 1;
		} else {
			q20pm_spm_init(&daemon.spm[i], daemon.shadow[i]);
			if (daemon.apply)
				fprintf(stderr, "q20pmd: SPM block %u has no address, writes are discarded\n", i);
		}
	}

	q20pm_bb10_init(&daemon.bb);
	q20pm_actions_init(&daemon.actions, &action_ops, daemon.deadline);
	q20pm_bb10_bind_actions(&daemon.bb, &daemon.actions);
	q20pm_sleep_init(&daemon.sleep, &sleep_ops, &daemon.bb.registry);
	q20pm_set_log_hook(log_message);

	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);

	fprintf(stderr, "q20pmd: %s, %zu LPRs, %zu modes, %zu recipes\n",
		daemon.apply ? "applying to hardware" : "dry run",
		daemon.bb.registry.lpr_count, daemon.bb.mode_count,
		daemon.bb.recipe_count);
	for (cycle = 0; cycle < count && !stop; cycle++) {
		q20pm_sleep_perform_lpm(&daemon.sleep, 10000, duration_ms);
		usleep(10 * 1000);
	}

	if (daemon.verbose)
		fprintf(stderr, "q20pmd: history core0: 0x%08x 0x%08x\n",
			daemon.sleep.history[0][0], daemon.sleep.history[0][1]);
	if (daemon.apply)
		for (i = 0; i < 3; i++)
			if (daemon.mapped[i])
				q20pm_mmio_close(&daemon.mmio[i]);
	return EXIT_SUCCESS;
}
