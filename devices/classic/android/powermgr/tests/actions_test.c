/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/actions.h>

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

static char log_buf[1024];
static size_t log_len;

static void log_add(const char *text)
{
	size_t n = strlen(text);

	if (log_len + n < sizeof(log_buf)) {
		memcpy(log_buf + log_len, text, n);
		log_len += n;
		log_buf[log_len] = '\0';
	}
}

static void log_reset(void)
{
	log_len = 0;
	log_buf[0] = '\0';
}

static void expect(const char *expected)
{
	if (strcmp(log_buf, expected) != 0) {
		fprintf(stderr, "log:\n  got  %s\n  want %s\n", log_buf, expected);
		failures++;
	}
	log_reset();
}

static void mock_begin(void) { log_add("begin;"); }
static void mock_end(void) { log_add("end;"); }

static void mock_put(uint32_t resource, uint32_t size, const void *data)
{
	const uint32_t *words = data;
	char text[96];

	snprintf(text, sizeof(text), "put(%u,%u,%08x,%08x,%08x);", resource, size,
		 words[0], size >= 8 ? words[1] : 0,
		 size >= 12 ? words[2] : 0);
	log_add(text);
}

static void mock_trigger(uint32_t relative)
{
	char text[32];

	snprintf(text, sizeof(text), "trig(%u);", relative);
	log_add(text);
}

static void mock_lpm(uint32_t lpm, uint32_t core)
{
	char text[32];

	snprintf(text, sizeof(text), "lpm(%u,%u);", lpm, core);
	log_add(text);
}

static void mock_spm(uint32_t core, uint32_t enable)
{
	char text[32];

	snprintf(text, sizeof(text), "spm(%u,%u);", core, enable);
	log_add(text);
}

static void mock_bypass(uint32_t core, uint32_t mode)
{
	char text[32];

	snprintf(text, sizeof(text), "byp(%u,%u);", core, mode);
	log_add(text);
}

static void mock_apps(uint32_t cpu, uint32_t mode)
{
	char text[32];

	snprintf(text, sizeof(text), "app(%u,%u);", cpu, mode);
	log_add(text);
}

static void mock_tsens_disable(void) { log_add("tdis;"); }
static void mock_tsens_enable(void) { log_add("ten;"); }

static q20pm_tick_t ticks[8];
static size_t tick_index;

static q20pm_tick_t mock_tick(void)
{
	return ticks[tick_index < 8 ? tick_index++ : 7];
}

static const struct q20pm_action_ops ops = {
	.rpmsleep_begin = mock_begin,
	.rpmsleep_put_sleep = mock_put,
	.rpmsleep_end = mock_end,
	.rpmsleep_set_timed_trigger = mock_trigger,
	.spm_set_low_power_mode = mock_lpm,
	.spm_enable = mock_spm,
	.spm_set_rpm_bypass = mock_bypass,
	.apps_shutdown = mock_apps,
	.tsens_disable = mock_tsens_disable,
	.tsens_enable = mock_tsens_enable,
	.timetick = mock_tick,
};

int main(void)
{
	uint32_t deadline[2] = { 0, 0 };
	struct q20pm_actions actions;

	q20pm_actions_init(&actions, &ops, deadline);
	log_reset();

	/* vdd_dig.min_level_0 enter votes the three rails and stops the
	 * thermal sensor; exit brings it back. */
	q20pm_vdd_dig_min_enter(&actions);
	expect("put(61,8,008b71b0,00000401,00000000);put(32,8,0088339c,04800401,00000000);put(30,8,0092b128,069323e8,00000000);tdis;");
	q20pm_vdd_dig_min_exit(&actions);
	expect("ten;");

	/* SVS variant votes two rails. */
	q20pm_vdd_dig_svs_min_enter(&actions);
	expect("put(61,8,008e7ef0,00000401,00000000);put(32,8,008e7ef0,04800401,00000000);");

	/* swfi_core0 clock gate: SPM low power mode 0 on core 0, enable,
	 * then the WFI callout. */
	q20pm_swfi0_clk_gate_enter(&actions);
	expect("lpm(0,0);spm(0,1);app(1,1);");
	q20pm_swfi0_clk_gate_exit(&actions);
	expect("spm(0,0);");

	/* L2 cache modes run SPM on core 2. */
	q20pm_l2_no_retention_enter(&actions);
	expect("lpm(9,2);spm(2,1);");
	q20pm_l2_no_retention_exit(&actions);
	expect("spm(2,0);");
	q20pm_l2_retention_enter(&actions);
	expect("lpm(7,2);byp(0,2);spm(2,1);");
	q20pm_l2_retention_exit(&actions);
	log_reset();

	/* The l2cache power collapse counts entries: first 1, second 3
	 * (or 7 when the flag is set), and the exit decrements. */
	actions.l2_flag = 0;
	q20pm_swfi0_l2cache_power_collapse_enter(&actions);
	expect("app(2,1);");
	q20pm_swfi0_l2cache_power_collapse_enter(&actions);
	expect("app(2,3);");
	q20pm_swfi0_l2cache_power_collapse_exit(&actions);
	q20pm_swfi0_l2cache_power_collapse_exit(&actions);
	actions.l2_flag = 1;
	q20pm_swfi0_l2cache_power_collapse_enter(&actions);
	expect("app(2,1);");
	q20pm_swfi0_l2cache_power_collapse_enter(&actions);
	expect("app(2,7);");
	q20pm_swfi0_l2cache_power_collapse_exit(&actions);
	q20pm_swfi0_l2cache_power_collapse_exit(&actions);

	/* spm handshake enter arms the per-core deadline. */
	ticks[0] = 1000;
	ticks[1] = 1050;
	tick_index = 0;
	q20pm_spm_core0_handshake_enter(&actions, 250);
	CHECK(deadline[0] == 1250);
	q20pm_spm_core1_handshake_enter(&actions, 100);
	CHECK(deadline[1] == 1150);

	/* rpm.handshake sends the selectors and the nearest deadline as a
	 * relative trigger: tick 100, deadlines 1000 and 500 -> 500. */
	deadline[0] = 1000;
	deadline[1] = 500;
	ticks[0] = 100;
	ticks[1] = 110;
	ticks[2] = 120;
	tick_index = 0;
	q20pm_rpm_handshake_enter(&actions);
	expect("begin;put(1,12,fffefcff,ffffffff,ffffffff);trig(380);");

	/* rpm_batch.send_handshake pushes the page. */
	q20pm_rpm_batch_send_handshake_enter(&actions);
	expect("put(9,4,00000000,00000000,00000000);end;");

	/* ab: minimum puts zero, nominal puts the 200000 us value. */
	q20pm_afab_min_enter(&actions);
	expect("put(8,4,00000000,00000000,00000000);put(16,4,00000000,00000000,00000000);");
	q20pm_afab_nom_enter(&actions);
	expect("put(8,4,00030d40,00000000,00000000);put(16,4,00030d40,00000000,00000000);");

	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return EXIT_FAILURE;
	}
	printf("actions_test: all checks passed\n");
	return EXIT_SUCCESS;
}
