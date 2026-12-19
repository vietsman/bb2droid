/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/hal_spm.h>

void q20pm_spm_enable(struct q20pm_spm *spm, uint32_t enable)
{
	spm->regs[Q20PM_SPM_CTL / 4] =
		(enable & 1u) | (spm->regs[Q20PM_SPM_CTL / 4] & 0xfffffffeu);
}

void q20pm_spm_config_ctl(struct q20pm_spm *spm, uint32_t mode, uint32_t a,
			 uint32_t b, uint32_t c)
{
	uint32_t value = (mode << 4 | c | b << 3 | a << 1) & 0x7ffu;

	spm->regs[Q20PM_SPM_CTL / 4] =
		(spm->regs[Q20PM_SPM_CTL / 4] & 0xfffff800u) | value;
}

int q20pm_spm_set_low_power_mode(struct q20pm_spm *spm, unsigned int core,
				 uint32_t lpm_id)
{
	uint32_t offset = 0;
	size_t i;

	if (core >= 3 || lpm_id >= 10)
		return -1;
	for (i = 0; i < q20pm_spm_lpm_count(core); i++) {
		if (q20pm_spm_lpms[core][i].id == lpm_id) {
			spm->regs[Q20PM_SPM_CTL / 4] =
				(spm->regs[Q20PM_SPM_CTL / 4] & 0xfffff80fu) |
				((offset & 0x7fu) << 4);
			return 0;
		}
		offset += q20pm_spm_lpms[core][i].length;
	}
	return -1;
}

int q20pm_spm_program_low_power_mode(struct q20pm_spm *spm, unsigned int core,
				     uint32_t lpm_id)
{
	size_t i;

	if (!spm->initialized)
		return -1;
	if (spm->current_lpm == lpm_id)
		return 0;
	for (i = 0; i < q20pm_spm_lpm_count(core); i++) {
		if (q20pm_spm_lpms[core][i].id == lpm_id) {
			q20pm_spm_program_lpm(spm, &q20pm_spm_lpms[core][i]);
			spm->current_lpm = lpm_id;
			return 0;
		}
	}
	return -1;
}

void q20pm_spm_config_pmic_data0(struct q20pm_spm *spm, uint32_t data,
				 uint32_t mask)
{
	spm->regs[Q20PM_SPM_PMIC_DATA0 / 4] =
		(data << 16) | mask |
		(spm->regs[Q20PM_SPM_PMIC_DATA0 / 4] & 0xff00ff00u);
}

void q20pm_spm_config_pmic_data1(struct q20pm_spm *spm, uint32_t data,
				 uint32_t mask)
{
	spm->regs[Q20PM_SPM_PMIC_DATA1 / 4] =
		(data << 16) | mask |
		(spm->regs[Q20PM_SPM_PMIC_DATA1 / 4] & 0xff00ff00u);
}

void q20pm_spm_config_clk_div(struct q20pm_spm *spm, uint32_t divider)
{
	spm->regs[Q20PM_SPM_CFG / 4] =
		(divider & 0x1fu) | (spm->regs[Q20PM_SPM_CFG / 4] & 0xffffffe0u);
}

void q20pm_spm_config_pmic_interface(struct q20pm_spm *spm, uint32_t enable)
{
	spm->regs[Q20PM_SPM_CFG / 4] =
		((enable & 1u) << 5) | (spm->regs[Q20PM_SPM_CFG / 4] & 0xffffffdfu);
}

void q20pm_spm_config_vctl(struct q20pm_spm *spm, uint32_t value)
{
	spm->regs[Q20PM_SPM_VCTL / 4] =
		(spm->regs[Q20PM_SPM_VCTL / 4] & 0xffff0000u) | (value & 0xffffu);
}

uint8_t q20pm_spm_get_vctl(struct q20pm_spm *spm)
{
	return (uint8_t)spm->regs[Q20PM_SPM_VCTL / 4];
}

uint32_t q20pm_spm_get_saw_info(struct q20pm_spm *spm)
{
	return spm->regs[Q20PM_SPM_INFO / 4];
}

uint32_t q20pm_spm_get_saw_status0(struct q20pm_spm *spm, unsigned int core)
{
	uint32_t mask = core == 2 ? 0x7fffffu : 0x3fffffu;

	return spm->regs[Q20PM_SPM_SAW_STATUS0 / 4] & mask;
}

uint32_t q20pm_spm_get_saw_status1(struct q20pm_spm *spm)
{
	return spm->regs[Q20PM_SPM_SAW_STATUS1 / 4];
}

void q20pm_spm_reset(struct q20pm_spm *spm)
{
	spm->regs[Q20PM_SPM_RESET / 4] |= 1u;
}

/*
 * vaddr 0x42ce0..0x42d20 of powermgr_asic_8960.so.  LPM 0 and 7 are the
 * two-byte "03 0f" sequence; 2, 3, 8 and 9 are the core shutdown
 * sequences, whose byte at patch_offset is the RPM handshake command
 * (3 or 7).
 */
const uint8_t q20pm_spm_commands[0x40] = {
	0x03, 0x0f, 0x00, 0x24, 0x54, 0x10, 0x09, 0x03, 0x01, 0x10, 0x54, 0x30,
	0x0c, 0x24, 0x30, 0x0f, 0x00, 0x24, 0x54, 0x10, 0x09, 0x07, 0x01, 0x0b,
	0x10, 0x54, 0x30, 0x0c, 0x24, 0x30, 0x0f, 0x03, 0x0f, 0x00, 0x20, 0x34,
	0x64, 0x48, 0x07, 0x48, 0x20, 0x50, 0x64, 0x04, 0x34, 0x50, 0x0f, 0x00,
	0x10, 0x34, 0x64, 0x48, 0x07, 0x48, 0x10, 0x50, 0x64, 0x04, 0x34, 0x50,
	0x0f, 0x00, 0x00, 0x00,
};

const struct q20pm_spm_lpm q20pm_spm_lpms[3][Q20PM_SPM_LPMS_PER_CORE] = {
	{
		{ 0, 0x00, 2, 0 },
		{ 2, 0x02, 14, 5 },
		{ 3, 0x10, 15, 5 },
	},
	{
		{ 0, 0x00, 2, 0 },
		{ 2, 0x02, 14, 5 },
		{ 3, 0x10, 15, 5 },
	},
	{
		{ 7, 0x1f, 2, 0 },
		{ 8, 0x21, 14, 5 },
		{ 9, 0x2f, 14, 5 },
	},
};

size_t q20pm_spm_lpm_count(unsigned int core)
{
	size_t i;

	if (core >= 3)
		return 0;
	for (i = 0; i < Q20PM_SPM_LPMS_PER_CORE; i++)
		if (q20pm_spm_lpms[core][i].length == 0)
			break;
	return i;
}

void q20pm_spm_program_lpm(struct q20pm_spm *spm, const struct q20pm_spm_lpm *lpm)
{
	uint32_t i;

	for (i = 0; i < lpm->length; i++) {
		uint32_t byte = spm->commands[lpm->command + i];
		uint32_t lane = i & 3;
		uint32_t mask = 0x7fu << (lane * 8);
		volatile uint32_t *word =
			&spm->regs[(Q20PM_SPM_CMD_RAM / 4) + (i >> 2)];

		*word = (*word & ~mask) | ((byte & 0x7fu) << (lane * 8));
	}
}

void q20pm_spm_init(struct q20pm_spm *spm, volatile uint32_t *regs)
{
	uint32_t i;

	spm->regs = regs;
	spm->initialized = true;
	spm->current_lpm = 0;
	for (i = 0; i < sizeof(spm->commands); i++)
		spm->commands[i] = q20pm_spm_commands[i];
}

void q20pm_spm_set_rpm_handshake_mode(struct q20pm_spm *spm,
				      unsigned int core, uint32_t mode)
{
	uint32_t value = mode == 1 ? 3 : 7;
	size_t count = q20pm_spm_lpm_count(core);
	size_t i;

	for (i = 0; i < count; i++) {
		const struct q20pm_spm_lpm *lpm = &q20pm_spm_lpms[core][i];

		if (lpm->length != 0)
			spm->commands[lpm->command + lpm->patch_offset] = (uint8_t)value;
	}
}
