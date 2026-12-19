/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#ifndef Q20PM_HAL_SPM_H
#define Q20PM_HAL_SPM_H

#include <stdbool.h>
#include <stddef.h>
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
	/* Mutable copy of the command bytes: the RPM handshake mode patches
	 * them before they are programmed into the command RAM. */
	uint8_t commands[0x40];
	/* Per-core state at +0x5a648/+0x5a654 in the binary. */
	bool initialized;
	uint32_t current_lpm;
};

/* Copy the BB10 command bytes into the block. */
void q20pm_spm_init(struct q20pm_spm *spm, volatile uint32_t *regs);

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

/* HAL_spm_SetLowPowerMode 0x2d730: write the command-RAM offset of an LPM -
 * the sum of the lengths of the LPMs before it - into control bits 4-10.
 * Returns 0 when the LPM exists, -1 otherwise. */
int q20pm_spm_set_low_power_mode(struct q20pm_spm *spm, unsigned int core,
				 uint32_t lpm_id);

/* HAL_spm_ProgramLowPowerMode 0x2d7e0: program an LPM's command bytes once,
 * remembering the current one.  Returns 0 on success, -1 for an unknown LPM
 * or an uninitialised block. */
int q20pm_spm_program_low_power_mode(struct q20pm_spm *spm, unsigned int core,
				     uint32_t lpm_id);

/* HAL_spm_ConfigPMICData0 0x2daf8 / HAL_spm_ConfigPMICData1 0x2db28. */
void q20pm_spm_config_pmic_data0(struct q20pm_spm *spm, uint32_t data,
				 uint32_t mask);
void q20pm_spm_config_pmic_data1(struct q20pm_spm *spm, uint32_t data,
				 uint32_t mask);

/* Further SPM registers: configuration and SAW state. */
#define Q20PM_SPM_INFO 0x04
#define Q20PM_SPM_CFG 0x08
#define Q20PM_SPM_SAW_STATUS0 0x0c
#define Q20PM_SPM_SAW_STATUS1 0x10
#define Q20PM_SPM_VCTL 0x14
#define Q20PM_SPM_RESET 0x30

void q20pm_spm_config_clk_div(struct q20pm_spm *spm, uint32_t divider);
void q20pm_spm_config_pmic_interface(struct q20pm_spm *spm, uint32_t enable);
void q20pm_spm_config_vctl(struct q20pm_spm *spm, uint32_t value);
uint8_t q20pm_spm_get_vctl(struct q20pm_spm *spm);
uint32_t q20pm_spm_get_saw_info(struct q20pm_spm *spm);
/* The L2 block sees 23 status bits, the cores 22. */
uint32_t q20pm_spm_get_saw_status0(struct q20pm_spm *spm, unsigned int core);
uint32_t q20pm_spm_get_saw_status1(struct q20pm_spm *spm);
void q20pm_spm_reset(struct q20pm_spm *spm);

/*
 * The low-power-mode table (off_41518 at vaddr 0x42d20, command bytes at
 * 0x42ce0), read from the binary's data segment.  Each entry names an
 * LPM, the offset of its command bytes in q20pm_spm_commands, their
 * length, and the byte the RPM handshake mode patches.
 */
struct q20pm_spm_lpm {
	uint32_t id;
	uint32_t command; /* index into q20pm_spm_commands */
	uint8_t length;
	uint8_t patch_offset;
};

#define Q20PM_SPM_LPMS_PER_CORE 10
#define Q20PM_SPM_LPM_COUNT 3

extern const struct q20pm_spm_lpm q20pm_spm_lpms[3][Q20PM_SPM_LPMS_PER_CORE];
extern const uint8_t q20pm_spm_commands[0x40];

/* Number of LPMs an entry block declares (BSP_spm_GetNumSupportedLPMs 0x1d514):
 * the first entry with a zero length ends the list. */
size_t q20pm_spm_lpm_count(unsigned int core);

/*
 * Program one LPM's command bytes into the SPM command RAM
 * (sub_1D544 0x1d544): byte i lands in lane (i & 3) of word i >> 2,
 * masked to 7 bits.
 */
void q20pm_spm_program_lpm(struct q20pm_spm *spm, const struct q20pm_spm_lpm *lpm);

/*
 * HAL_spm_Set_RPM_HandshakeMode 0x1d8b8: for every LPM of the core, patch
 * the command byte at its patch offset with 3 (mode 1) or 7 (mode 0).
 */
void q20pm_spm_set_rpm_handshake_mode(struct q20pm_spm *spm,
				      unsigned int core, uint32_t mode);

#endif /* Q20PM_HAL_SPM_H */
