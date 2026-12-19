/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/hal_spm.h>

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

static uint32_t regs[0x100 / 4];
static struct q20pm_spm spm = { .regs = regs };

static void reset(uint32_t value)
{
	size_t i;

	for (i = 0; i < sizeof(regs) / sizeof(regs[0]); i++)
		regs[i] = value;
}

int main(void)
{
	q20pm_spm_init(&spm, regs);

	/* Enable only touches bit 0. */
	reset(0xdeadbeef);
	q20pm_spm_enable(&spm, 0);
	CHECK(regs[Q20PM_SPM_CTL / 4] == 0xdeadbeee);
	q20pm_spm_enable(&spm, 1);
	CHECK(regs[Q20PM_SPM_CTL / 4] == 0xdeadbeef);

	/* Control fields: mode 0x12, a=1, b=1, c=1 -> 0x12b. */
	reset(0xffffffff);
	q20pm_spm_config_ctl(&spm, 0x12, 1, 1, 1);
	CHECK(regs[Q20PM_SPM_CTL / 4] == 0xfffff92b);
	reset(0);
	q20pm_spm_config_ctl(&spm, 0x12, 1, 1, 1);
	CHECK(regs[Q20PM_SPM_CTL / 4] == 0x12b);

	/* Low power mode: the command-RAM offset of the LPM (the sum of
	 * the lengths before it) goes to bits 4-10.  Core 0: LPM 0 at 0,
	 * LPM 2 at 2, LPM 3 at 16; core 2: LPM 9 at 16. */
	reset(0xffffffff);
	CHECK(q20pm_spm_set_low_power_mode(&spm, 0, 0) == 0);
	CHECK(regs[Q20PM_SPM_CTL / 4] == 0xfffff80f);
	reset(0xffffffff);
	CHECK(q20pm_spm_set_low_power_mode(&spm, 0, 2) == 0);
	CHECK(regs[Q20PM_SPM_CTL / 4] == 0xfffff82f);
	reset(0xffffffff);
	CHECK(q20pm_spm_set_low_power_mode(&spm, 0, 3) == 0);
	CHECK(regs[Q20PM_SPM_CTL / 4] == 0xfffff90f);
	reset(0xffffffff);
	CHECK(q20pm_spm_set_low_power_mode(&spm, 2, 9) == 0);
	CHECK(regs[Q20PM_SPM_CTL / 4] == 0xfffff90f);
	reset(0x12345678);
	CHECK(q20pm_spm_set_low_power_mode(&spm, 0, 5) == -1);
	CHECK(regs[Q20PM_SPM_CTL / 4] == 0x12345678);

	/* PMIC data words keep 0xff00ff00 and take the rest. */
	reset(0xffffffff);
	q20pm_spm_config_pmic_data0(&spm, 0xabcd, 0x1234);
	CHECK(regs[Q20PM_SPM_PMIC_DATA0 / 4] == 0xffcdff34);
	reset(0);
	q20pm_spm_config_pmic_data0(&spm, 0xabcd, 0x1234);
	CHECK(regs[Q20PM_SPM_PMIC_DATA0 / 4] == 0xabcd1234);
	reset(0xffffffff);
	q20pm_spm_config_pmic_data1(&spm, 0x1111, 0x2222);
	CHECK(regs[Q20PM_SPM_PMIC_DATA1 / 4] == 0xff11ff22);

	/* Nothing else is written. */
	reset(0xa5a5a5a5);
	q20pm_spm_config_pmic_data0(&spm, 1, 2);
	CHECK(regs[0] == 0xa5a5a5a5);
	CHECK(regs[Q20PM_SPM_CTL / 4] == 0xa5a5a5a5);

	/* Low-power-mode table: three LPMs per core, and programming LPM 2 of
	 * core 0 packs its 14 command bytes into the command RAM. */
	CHECK(q20pm_spm_lpm_count(0) == 3);
	CHECK(q20pm_spm_lpm_count(2) == 3);
	memset(regs, 0, sizeof(regs));
	q20pm_spm_program_lpm(&spm, &q20pm_spm_lpms[0][1]); /* id 2 */
	CHECK(regs[Q20PM_SPM_CMD_RAM / 4] == 0x10542400);
	CHECK(regs[Q20PM_SPM_CMD_RAM / 4 + 1] == 0x10010309);
	CHECK(regs[Q20PM_SPM_CMD_RAM / 4 + 2] == 0x240c3054);
	CHECK(regs[Q20PM_SPM_CMD_RAM / 4 + 3] == 0x00000f30);

	/* ProgramLowPowerMode programs once and remembers the LPM. */
	{
		q20pm_spm_set_rpm_handshake_mode(&spm, 0, 1);
		memset(regs, 0, sizeof(regs));
		spm.current_lpm = 0xffffffff;
		CHECK(q20pm_spm_program_low_power_mode(&spm, 0, 2) == 0);
		CHECK(regs[Q20PM_SPM_CMD_RAM / 4] == 0x10542400);
		CHECK(regs[Q20PM_SPM_CMD_RAM / 4 + 1] == 0x10010309);
		CHECK(spm.current_lpm == 2);
		regs[Q20PM_SPM_CMD_RAM / 4] = 0xdeadbeef;
		CHECK(q20pm_spm_program_low_power_mode(&spm, 0, 2) == 0);
		CHECK(regs[Q20PM_SPM_CMD_RAM / 4] == 0xdeadbeef);
		CHECK(q20pm_spm_program_low_power_mode(&spm, 0, 3) == 0);
		CHECK(spm.current_lpm == 3);
		spm.initialized = false;
		CHECK(q20pm_spm_program_low_power_mode(&spm, 0, 3) == -1);
		spm.initialized = true;
	}

	/* RPM handshake mode patches the command byte of every LPM of the
	 * core, and only that core. */
	q20pm_spm_set_rpm_handshake_mode(&spm, 0, 1);
	CHECK(spm.commands[0x02 + 5] == 3);
	CHECK(spm.commands[0x10 + 5] == 3);
	q20pm_spm_set_rpm_handshake_mode(&spm, 0, 0);
	CHECK(spm.commands[0x02 + 5] == 7);
	CHECK(spm.commands[0x10 + 5] == 7);
	CHECK(spm.commands[0x1f] == 0x03);
	memset(regs, 0, sizeof(regs));
	q20pm_spm_program_lpm(&spm, &q20pm_spm_lpms[0][1]);
	CHECK(regs[Q20PM_SPM_CMD_RAM / 4 + 1] == 0x10010709);

	/* Configuration and SAW state registers. */
	memset(regs, 0, sizeof(regs));
	q20pm_spm_config_clk_div(&spm, 0x15);
	CHECK(regs[Q20PM_SPM_CFG / 4] == 0x15);
	q20pm_spm_config_pmic_interface(&spm, 1);
	CHECK(regs[Q20PM_SPM_CFG / 4] == 0x35);
	q20pm_spm_config_pmic_interface(&spm, 0);
	CHECK(regs[Q20PM_SPM_CFG / 4] == 0x15);
	regs[Q20PM_SPM_VCTL / 4] = 0xaabbccdd;
	q20pm_spm_config_vctl(&spm, 0x1234);
	CHECK(regs[Q20PM_SPM_VCTL / 4] == 0xaabb1234);
	CHECK(q20pm_spm_get_vctl(&spm) == 0x34);
	regs[Q20PM_SPM_INFO / 4] = 0x11223344;
	CHECK(q20pm_spm_get_saw_info(&spm) == 0x11223344);
	regs[Q20PM_SPM_SAW_STATUS0 / 4] = 0xffffffff;
	CHECK(q20pm_spm_get_saw_status0(&spm, 0) == 0x3fffff);
	CHECK(q20pm_spm_get_saw_status0(&spm, 2) == 0x7fffff);
	regs[Q20PM_SPM_SAW_STATUS1 / 4] = 0x55667788;
	CHECK(q20pm_spm_get_saw_status1(&spm) == 0x55667788);
	regs[Q20PM_SPM_RESET / 4] = 0;
	q20pm_spm_reset(&spm);
	CHECK(regs[Q20PM_SPM_RESET / 4] == 1);

	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return EXIT_FAILURE;
	}
	printf("spm_test: all checks passed\n");
	return EXIT_SUCCESS;
}
