/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/hal_mpmint.h>

#include <stddef.h>

void q20pm_mpmint_init(struct q20pm_mpmint *mpm, volatile uint32_t *base,
		      void (*doorbell)(void))
{
	mpm->enable = base + 0x9d8 / 4;
	mpm->detect = base + 0x9e0 / 4;
	mpm->polarity = base + 0x9e8 / 4;
	mpm->clear = base + 0x9f0 / 4;
	mpm->wakeup = base + 0xdf8 / 4;
	mpm->sclk_count = base + 0x24 / 4;
	mpm->doorbell = doorbell;
}

static void set_bit(volatile uint32_t *word, uint32_t irq, bool on)
{
	uint32_t bit = 1u << (irq & 0x1f);

	if (on)
		word[irq >> 5] |= bit;
	else
		word[irq >> 5] &= ~bit;
}

void q20pm_mpmint_enable(struct q20pm_mpmint *mpm, uint32_t irq)
{
	set_bit(mpm->enable, irq, true);
	if (mpm->doorbell != NULL)
		mpm->doorbell();
}

void q20pm_mpmint_disable(struct q20pm_mpmint *mpm, uint32_t irq)
{
	set_bit(mpm->enable, irq, false);
	if (mpm->doorbell != NULL)
		mpm->doorbell();
}

void q20pm_mpmint_clear(struct q20pm_mpmint *mpm, uint32_t irq)
{
	mpm->clear[irq >> 5] |= 1u << (irq & 0x1f);
	if (mpm->doorbell != NULL)
		mpm->doorbell();
}

uint32_t q20pm_mpmint_get_pending(struct q20pm_mpmint *mpm, uint32_t index)
{
	/* The binary bounds the index by the number of masks with <=. */
	if (index > Q20PM_MPMINT_MASKS)
		return 0;
	return mpm->enable[index] & mpm->wakeup[index];
}

void q20pm_mpmint_mask_enable(struct q20pm_mpmint *mpm, uint32_t index,
			      uint32_t bits)
{
	if (index > Q20PM_MPMINT_MASKS)
		return;
	mpm->enable[index] |= bits;
	if (mpm->doorbell != NULL)
		mpm->doorbell();
}

void q20pm_mpmint_mask_disable(struct q20pm_mpmint *mpm, uint32_t index,
			       uint32_t bits)
{
	if (index > Q20PM_MPMINT_MASKS)
		return;
	mpm->enable[index] &= ~bits;
	if (mpm->doorbell != NULL)
		mpm->doorbell();
}

void q20pm_mpmint_mask_clear(struct q20pm_mpmint *mpm, uint32_t index,
			     uint32_t bits)
{
	if (index > Q20PM_MPMINT_MASKS)
		return;
	mpm->clear[index] = bits;
	if (mpm->doorbell != NULL)
		mpm->doorbell();
}

void q20pm_mpmint_all_enable(struct q20pm_mpmint *mpm)
{
	uint32_t i;

	for (i = 0; i < Q20PM_MPMINT_MASKS; i++)
		mpm->enable[i] = 0xffffffffu;
	if (mpm->doorbell != NULL)
		mpm->doorbell();
}

void q20pm_mpmint_all_disable(struct q20pm_mpmint *mpm)
{
	uint32_t i;

	for (i = 0; i < Q20PM_MPMINT_MASKS; i++)
		mpm->enable[i] = 0;
	if (mpm->doorbell != NULL)
		mpm->doorbell();
}

void q20pm_mpmint_all_clear(struct q20pm_mpmint *mpm)
{
	uint32_t i;

	for (i = 0; i < Q20PM_MPMINT_MASKS; i++)
		mpm->clear[i] = 0xffffffffu;
	if (mpm->doorbell != NULL)
		mpm->doorbell();
}

/*
 * HAL_mpm_GetCurrentSclkCount 0x1c398: read the MPM timer at block + 0x24
 * until two consecutive reads agree, so a tick boundary cannot return a
 * torn value.
 */
uint32_t q20pm_mpm_get_sclk_count(struct q20pm_mpmint *mpm)
{
	uint32_t value = *mpm->sclk_count;

	while (*mpm->sclk_count != value)
		value = *mpm->sclk_count;
	return value;
}

/*
 * sub_1C3C0 0x1c3c0 (the body of HAL_mpmint_SetTrigger): trigger 1 sets the
 * polarity bit, 2 the detect bit, 3 both, anything else clears both.
 */
void q20pm_mpmint_set_trigger(struct q20pm_mpmint *mpm, uint32_t irq,
			     uint32_t trigger)
{
	uint32_t bit = 1u << (irq & 0x1f);
	uint32_t index = irq >> 5;

	if ((trigger - 2) > 1)
		mpm->detect[index] &= ~bit;
	else
		mpm->detect[index] |= bit;
	if (trigger == 3 || trigger == 1)
		mpm->polarity[index] |= bit;
	else
		mpm->polarity[index] &= ~bit;
}

/*
 * HAL_mpmint_GetTrigger 0x1c6e8: 3 when detect and polarity are set, 2 for
 * detect only, 1 for polarity only, 0 for neither.  The binary also writes
 * the result back into the pin map; the port keeps the extracted map
 * constant.
 */
uint32_t q20pm_mpmint_get_trigger(struct q20pm_mpmint *mpm, uint32_t irq)
{
	uint32_t bit = 1u << (irq & 0x1f);
	uint32_t index = irq >> 5;
	bool detect = (mpm->detect[index] & bit) != 0;
	bool polarity = (mpm->polarity[index] & bit) != 0;

	if (detect)
		return polarity ? 3 : 2;
	return polarity ? 1 : 0;
}

/* HAL_mpmint_IsEnabled 0x1c864. */
bool q20pm_mpmint_is_enabled(struct q20pm_mpmint *mpm, uint32_t irq)
{
	return (mpm->enable[irq >> 5] & (1u << (irq & 0x1f))) != 0;
}

/* HAL_mpmint_IsPending 0x1c830: enabled and wakeup status. */
bool q20pm_mpmint_is_pending(struct q20pm_mpmint *mpm, uint32_t irq)
{
	uint32_t bit = 1u << (irq & 0x1f);
	uint32_t index = irq >> 5;

	return (mpm->enable[index] & mpm->wakeup[index] & bit) != 0;
}

/* HAL_mpmint_Reset 0x1c54c. */
void q20pm_mpmint_reset(struct q20pm_mpmint *mpm)
{
	q20pm_mpmint_all_disable(mpm);
	q20pm_mpmint_all_clear(mpm);
}

/* The pin map at off_414A4 (vaddr 0x42820): trigger and GPIO per pin. */
struct q20pm_mpm_pin q20pm_mpm_pins[64] = {
	{ 3, 65535 }, { 3, 5166 }, { 3, 65430 }, { 3, 65535 }, { 3, 10599 },
	{ 3, 10856 }, { 3, 11113 }, { 3, 11370 }, { 3, 11627 }, { 3, 1031 },
	{ 3, 1291 }, { 3, 2063 }, { 3, 2323 }, { 3, 2583 }, { 3, 3099 },
	{ 3, 3359 }, { 3, 3619 }, { 3, 255 }, { 3, 511 }, { 3, 9562 },
	{ 3, 9820 }, { 3, 767 }, { 3, 1023 }, { 3, 9045 }, { 3, 9299 },
	{ 3, 65535 }, { 3, 65535 }, { 3, 65535 }, { 3, 8447 }, { 3, 1290 },
	{ 3, 10342 }, { 3, 8785 }, { 3, 8526 }, { 3, 10078 }, { 3, 7752 },
	{ 3, 4135 }, { 3, 4907 }, { 3, 6205 }, { 3, 5682 }, { 3, 4650 },
	{ 3, 65535 }, { 3, 6462 }, { 3, 12364 }, { 3, 8011 }, { 3, 7494 },
	{ 3, 7237 }, { 3, 6979 }, { 3, 6721 }, { 3, 5946 }, { 3, 12086 },
	{ 3, 11828 }, { 3, 5425 }, { 3, 4392 }, { 3, 3877 }, { 3, 2840 },
	{ 3, 1806 }, { 3, 65535 }, { 1, 65535 }, { 1, 65535 }, { 1, 65535 },
	{ 1, 65535 }, { 1, 65535 }, { 1, 65535 }, { 1, 65535 },
};

/* HAL_mpmint_Init 0x1c760: every pin's trigger, then disable and clear. */
void q20pm_mpmint_init_all(struct q20pm_mpmint *mpm)
{
	uint32_t i;

	for (i = 0; i < 64; i++)
		q20pm_mpmint_set_trigger(mpm, i, q20pm_mpm_pins[i].trigger);
	q20pm_mpmint_all_disable(mpm);
	q20pm_mpmint_all_clear(mpm);
}

/* HAL_mpmint_GetNumber 0x1c7a4 and HAL_mpmint_GetNumberPhysical 0x1c7aa. */
uint32_t q20pm_mpmint_get_number(void)
{
	return 64;
}

/* HAL_mpmint_IsSupported 0x1c7b0. */
bool q20pm_mpmint_is_supported(uint32_t interrupt)
{
	return interrupt <= 0x3f;
}

/*
 * HAL_mpmint_IsGpio 0x1c80c: the GPIO byte of a pin, 0xff meaning none.
 * The binary does not bounds-check the pin; the port does.
 */
bool q20pm_mpmint_is_gpio(uint32_t pin, uint32_t *gpio)
{
	uint32_t value;

	if (pin >= 64)
		return false;
	value = q20pm_mpm_pins[pin].gpio & 0xff;
	if (value == 0xff)
		return false;
	*gpio = value;
	return true;
}

/* HAL_mpmint_IsGpioSupported 0x1c7de: find the pin carrying a GPIO. */
bool q20pm_mpmint_is_gpio_supported(uint32_t gpio, uint32_t *pin)
{
	uint32_t i;

	for (i = 0; i < 64; i++) {
		if ((q20pm_mpm_pins[i].gpio & 0xff) == gpio) {
			*pin = i;
			return true;
		}
	}
	return false;
}

/* HAL_mpmint_IsClearBefore 0x1c890: trigger 2 or 3. */
bool q20pm_mpmint_is_clear_before(uint32_t pin)
{
	if (pin >= 64)
		return false;
	return (q20pm_mpm_pins[pin].trigger - 2) <= 1;
}

/* mpmint_get_isr_tbl_index 0x1cf7c: interrupts 0..0x37 index themselves. */
bool q20pm_mpmint_isr_tbl_index(uint32_t irq, uint32_t *index)
{
	if (irq > 0x37)
		return false;
	*index = irq;
	return true;
}

/*
 * sub_1CAD0 0x1cad0: detect and polarity to the trigger value, 0 to 3;
 * 4 marks an invalid combination (the binary logs and returns it).
 */
uint32_t q20pm_mpmint_trigger_value(uint32_t detect, uint32_t polarity)
{
	if ((detect | polarity) == 0)
		return 0;
	if (detect == 0 && polarity == 1)
		return 1;
	if (detect == 1 && polarity == 0)
		return 2;
	if (detect == 1 && polarity == 1)
		return 3;
	return 4;
}

/*
 * The GPIO interrupt info the platform reads for a pin
 * (pwrMgrUtils_getGpioIntrInfo 0x14604): [1] pending, [2] block,
 * [3] trigger.  The callback returns 0 on success.
 */
typedef uint32_t (*q20pm_gpio_intr_info_fn)(uint32_t gpio, uint32_t info[5]);

/*
 * HAL_mpmint_update_gpio_wakeup_status 0x1c90c: enable each mapped GPIO's
 * MPM interrupt from its pending bit, then program the aggregate interrupt
 * 64 from the last info read.  Interrupt 64 indexes word 2 of the mask
 * arrays, past the two declared masks, exactly as the binary does.
 */
void q20pm_mpmint_update_gpio_wakeup_status(struct q20pm_mpmint *mpm,
					   q20pm_gpio_intr_info_fn get_gpio_intr_info,
					   bool deferred)
{
	static const uint8_t trigger_map[2][3] = { { 0, 2, 3 }, { 1, 3, 2 } };
	uint32_t info[5] = { 0, 0, 0, 0, 0 };
	uint32_t i;

	for (i = 0; i < 64; i++) {
		uint32_t gpio = q20pm_mpm_pins[i].gpio & 0xff;

		if (gpio == 0xff)
			continue;
		if (get_gpio_intr_info(gpio, info) != 0)
			continue;
		if (info[1] != 0)
			mpm->enable[i >> 5] |= 1u << (i & 0x1f);
		else
			mpm->enable[i >> 5] &= ~(1u << (i & 0x1f));
	}
	if (info[2] <= 1 && info[3] <= 2)
		q20pm_mpmint_set_trigger(mpm, 64, trigger_map[info[2]][info[3]]);
	if (!deferred && mpm->doorbell != NULL)
		mpm->doorbell();
}

/* HAL_mpmint_setup_interrupts 0x1c8b0. */
void q20pm_mpmint_setup_interrupts(struct q20pm_mpmint *mpm,
				  const struct q20pm_mpmint_entry *entries,
				  size_t count, bool deferred)
{
	size_t i;

	for (i = 0; i < count; i++) {
		uint32_t pin = entries[i].pin;

		q20pm_mpmint_set_trigger(mpm, pin, entries[i].trigger);
		if (pin < 64)
			q20pm_mpm_pins[pin].trigger = entries[i].trigger;
		if (entries[i].enable == 1)
			mpm->enable[pin >> 5] |= 1u << (pin & 0x1f);
		else
			mpm->enable[pin >> 5] &= ~(1u << (pin & 0x1f));
	}
	if (!deferred && mpm->doorbell != NULL)
		mpm->doorbell();
}
