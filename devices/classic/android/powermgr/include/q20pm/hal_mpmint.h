/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#ifndef Q20PM_HAL_MPMINT_H
#define Q20PM_HAL_MPMINT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * MPM interrupt controller, ported from powermgr_asic_8960.so.
 *
 * The register layout comes from HAL_mpmint_InitializeRegisterLayout
 * 0x2ca00, which points the controller at the RPM message page words
 * the MPM consumes:
 *   enable/mask  0x9d8   detect      0x9e0   polarity    0x9e8
 *   clear        0x9f0   wakeup      0xdf8
 * There are two 32-bit mask words (HAL_mpmint_GetNumberMasks 0x2c4ac).
 * Each change is followed by a doorbell write (vmpm_send_interrupt
 * 0x2c9e4: value 2 at block + 8); the platform supplies it.
 */

#define Q20PM_MPMINT_MASKS 2

struct q20pm_mpmint {
	volatile uint32_t *enable;   /* +0x9d8 */
	volatile uint32_t *detect;   /* +0x9e0 */
	volatile uint32_t *polarity; /* +0x9e8 */
	volatile uint32_t *clear;    /* +0x9f0 */
	volatile uint32_t *wakeup;   /* +0xdf8 */
	volatile uint32_t *sclk_count; /* +0x24 */
	void (*doorbell)(void);
};

void q20pm_mpmint_init(struct q20pm_mpmint *mpm, volatile uint32_t *base,
		      void (*doorbell)(void));

void q20pm_mpmint_enable(struct q20pm_mpmint *mpm, uint32_t irq);
void q20pm_mpmint_disable(struct q20pm_mpmint *mpm, uint32_t irq);
void q20pm_mpmint_clear(struct q20pm_mpmint *mpm, uint32_t irq);

/* HAL_mpmint_GetPending 0x2c68c: enabled AND wakeup status, by word. */
uint32_t q20pm_mpmint_get_pending(struct q20pm_mpmint *mpm, uint32_t index);

void q20pm_mpmint_mask_enable(struct q20pm_mpmint *mpm, uint32_t index,
			      uint32_t bits);
void q20pm_mpmint_mask_disable(struct q20pm_mpmint *mpm, uint32_t index,
			       uint32_t bits);
void q20pm_mpmint_mask_clear(struct q20pm_mpmint *mpm, uint32_t index,
			     uint32_t bits);

void q20pm_mpmint_all_enable(struct q20pm_mpmint *mpm);
void q20pm_mpmint_all_disable(struct q20pm_mpmint *mpm);
void q20pm_mpmint_all_clear(struct q20pm_mpmint *mpm);

/* HAL_mpm_GetCurrentSclkCount 0x1c398: the MPM timer, read stably. */
uint32_t q20pm_mpm_get_sclk_count(struct q20pm_mpmint *mpm);

/*
 * sub_1C3C0 0x1c3c0, the body of HAL_mpmint_SetTrigger: trigger 1 sets the
 * polarity bit, 2 the detect bit, 3 both, anything else clears both.  The
 * caller rings the doorbell.
 */
void q20pm_mpmint_set_trigger(struct q20pm_mpmint *mpm, uint32_t irq,
			     uint32_t trigger);

/* HAL_mpmint_GetTrigger 0x1c6e8. */
uint32_t q20pm_mpmint_get_trigger(struct q20pm_mpmint *mpm, uint32_t irq);

/* HAL_mpmint_IsEnabled 0x1c864 / HAL_mpmint_IsPending 0x1c830. */
bool q20pm_mpmint_is_enabled(struct q20pm_mpmint *mpm, uint32_t irq);
bool q20pm_mpmint_is_pending(struct q20pm_mpmint *mpm, uint32_t irq);

/* HAL_mpmint_Reset 0x1c54c. */
void q20pm_mpmint_reset(struct q20pm_mpmint *mpm);

/* Pin map entry at off_414A4: trigger configuration and GPIO number. */
struct q20pm_mpm_pin {
	uint32_t trigger;
	uint32_t gpio;
};

/* Mutable, as in the binary: HAL_mpmint_GetTrigger and
 * HAL_mpmint_setup_interrupts write triggers back into it. */
extern struct q20pm_mpm_pin q20pm_mpm_pins[64];

/* One entry of the 12-byte interrupt table that setup_interrupts walks. */
struct q20pm_mpmint_entry {
	uint32_t pin;     /* +0 */
	uint32_t master;  /* +4 */
	uint8_t trigger;  /* +8 */
	uint8_t enable;   /* +9 */
	uint16_t pad;     /* +10 */
};

/*
 * HAL_mpmint_setup_interrupts 0x1c8b0: for every entry set the trigger,
 * store it in the pin map and set the enable bit; ring the doorbell unless
 * deferred.
 */
void q20pm_mpmint_setup_interrupts(struct q20pm_mpmint *mpm,
				  const struct q20pm_mpmint_entry *entries,
				  size_t count, bool deferred);

/* HAL_mpmint_Init 0x1c760: apply every pin's trigger, disable and clear. */
void q20pm_mpmint_init_all(struct q20pm_mpmint *mpm);

/* HAL_mpmint_GetNumber 0x1c7a4 / GetNumberPhysical 0x1c7aa: 64. */
uint32_t q20pm_mpmint_get_number(void);

/* HAL_mpmint_IsSupported 0x1c7b0: interrupt <= 0x3f. */
bool q20pm_mpmint_is_supported(uint32_t interrupt);

/* HAL_mpmint_IsGpio 0x1c80c / IsGpioSupported 0x1c7de, over the pin map. */
bool q20pm_mpmint_is_gpio(uint32_t pin, uint32_t *gpio);
bool q20pm_mpmint_is_gpio_supported(uint32_t gpio, uint32_t *pin);

/* HAL_mpmint_IsClearBefore 0x1c890: the pin's trigger is 2 or 3. */
bool q20pm_mpmint_is_clear_before(uint32_t pin);

/* mpmint_get_isr_tbl_index 0x1cf7c: interrupts 0..0x37 index themselves. */
bool q20pm_mpmint_isr_tbl_index(uint32_t irq, uint32_t *index);

/* sub_1CAD0 0x1cad0: detect and polarity to trigger 0-3, 4 if invalid. */
uint32_t q20pm_mpmint_trigger_value(uint32_t detect, uint32_t polarity);

/* The GPIO interrupt info the platform reads for a pin
 * (pwrMgrUtils_getGpioIntrInfo 0x14604): [1] pending, [2] block,
 * [3] trigger.  Returns 0 on success. */
typedef uint32_t (*q20pm_gpio_intr_info_fn)(uint32_t gpio, uint32_t info[5]);

/* HAL_mpmint_update_gpio_wakeup_status 0x1c90c. */
void q20pm_mpmint_update_gpio_wakeup_status(struct q20pm_mpmint *mpm,
					   q20pm_gpio_intr_info_fn get_gpio_intr_info,
					   bool deferred);

#endif /* Q20PM_HAL_MPMINT_H */
