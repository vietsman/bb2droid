/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#ifndef Q20PM_HAL_SPM_H
#define Q20PM_HAL_SPM_H

#include <stdbool.h>
#include <stdint.h>

/*
 * SPM (Subsystem Power Manager) register operations, ported from
 * powermgr_asic_8960.so.  The binary reaches its register block through
 * GOT pointers (HAL_spm_Enable 0x2dbd4); here the block is injected, so
 * the port keeps the exact offsets, masks and shifts and the platform
 * layer supplies the mapped addresses.
 */

struct q20pm_spm {
	volatile uint32_t *regs;
};

/* Register offsets in the SPM block. */
#define Q20PM_SPM_CTL 0x20
#define Q20PM_SPM_PMIC_DATA0 0x28
#define Q20PM_SPM_PMIC_DATA1 0x2c
#define Q20PM_SPM_CMD_RAM 0x80

/* HAL_spm_Enable 0x2dbd4: bit 0 of the control register. */
void q20pm_spm_enable(struct q20pm_spm *spm, uint32_t enable);

/*
 * HAL_spm_ConfigSpmCtl 0x2da54: control fields, kept as raw arguments
 * because the binary does not name them:
 *   bits 4-10 = mode, bits 1-2 = a, bit 3 = b, bit 0 = c.
 */
void q20pm_spm_config_ctl(struct q20pm_spm *spm, uint32_t mode, uint32_t a,
			 uint32_t b, uint32_t c);

/* HAL_spm_SetLowPowerMode 0x2d730: bits 4-10 of the control register. */
void q20pm_spm_set_low_power_mode(struct q20pm_spm *spm, uint32_t lpm_index);

/* HAL_spm_ConfigPMICData0 0x2daf8 / HAL_spm_ConfigPMICData1 0x2db28. */
void q20pm_spm_config_pmic_data0(struct q20pm_spm *spm, uint32_t data,
				 uint32_t mask);
void q20pm_spm_config_pmic_data1(struct q20pm_spm *spm, uint32_t data,
				 uint32_t mask);

#endif /* Q20PM_HAL_SPM_H */
