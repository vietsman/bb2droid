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

void q20pm_spm_set_low_power_mode(struct q20pm_spm *spm, uint32_t lpm_index)
{
	spm->regs[Q20PM_SPM_CTL / 4] =
		(spm->regs[Q20PM_SPM_CTL / 4] & 0xfffff80fu) |
		((lpm_index & 0x7fu) << 4);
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
