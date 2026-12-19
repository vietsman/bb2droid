/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/hal_mpmint.h>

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

static uint32_t regs[0xe00 / 4];
static unsigned int rings;

static uint32_t gpio_pending;
static uint32_t gpio_block;
static uint32_t gpio_trigger;

static uint32_t mock_gpio_info(uint32_t gpio, uint32_t info[5])
{
	(void)gpio;
	info[1] = gpio_pending;
	info[2] = gpio_block;
	info[3] = gpio_trigger;
	return 0;
}

static void doorbell(void)
{
	rings++;
}

int main(void)
{
	struct q20pm_mpmint mpm;

	memset(regs, 0, sizeof(regs));
	rings = 0;
	q20pm_mpmint_init(&mpm, regs, doorbell);

	/* The layout points at the documented words. */
	CHECK(mpm.enable == &regs[0x9d8 / 4]);
	CHECK(mpm.detect == &regs[0x9e0 / 4]);
	CHECK(mpm.polarity == &regs[0x9e8 / 4]);
	CHECK(mpm.clear == &regs[0x9f0 / 4]);
	CHECK(mpm.wakeup == &regs[0xdf8 / 4]);

	/* Enable and disable are bit operations on two words, each followed
	 * by one doorbell. */
	q20pm_mpmint_enable(&mpm, 5);
	CHECK(regs[0x9d8 / 4] == (1u << 5));
	CHECK(rings == 1);
	q20pm_mpmint_enable(&mpm, 33);
	CHECK(regs[0x9d8 / 4] == (1u << 5));
	CHECK(regs[0x9d8 / 4 + 1] == (1u << 1));
	q20pm_mpmint_disable(&mpm, 5);
	CHECK(regs[0x9d8 / 4] == 0);
	CHECK(rings == 3);

	/* Clear writes into the clear word. */
	q20pm_mpmint_clear(&mpm, 33);
	CHECK(regs[0x9f0 / 4 + 1] == 2);
	CHECK(rings == 4);

	/* Pending is enable AND wakeup status. */
	regs[0x9d8 / 4] = 0xff;
	regs[0xdf8 / 4] = 0x0f;
	CHECK(q20pm_mpmint_get_pending(&mpm, 0) == 0x0f);
	CHECK(q20pm_mpmint_get_pending(&mpm, 1) == 0);
	CHECK(q20pm_mpmint_get_pending(&mpm, 3) == 0);

	/* Mask operations work on the selected word. */
	regs[0x9d8 / 4 + 1] = 0;
	q20pm_mpmint_mask_enable(&mpm, 1, 0x10);
	CHECK(regs[0x9d8 / 4 + 1] == 0x10);
	q20pm_mpmint_mask_disable(&mpm, 1, 0x10);
	CHECK(regs[0x9d8 / 4 + 1] == 0);
	q20pm_mpmint_mask_clear(&mpm, 0, 0x80000000);
	CHECK(regs[0x9f0 / 4] == 0x80000000);

	/* All operations touch both words. */
	q20pm_mpmint_all_enable(&mpm);
	CHECK(regs[0x9d8 / 4] == 0xffffffff && regs[0x9d8 / 4 + 1] == 0xffffffff);
	q20pm_mpmint_all_disable(&mpm);
	CHECK(regs[0x9d8 / 4] == 0 && regs[0x9d8 / 4 + 1] == 0);
	q20pm_mpmint_all_clear(&mpm);
	CHECK(regs[0x9f0 / 4] == 0xffffffff && regs[0x9f0 / 4 + 1] == 0xffffffff);

	/* The MPM timer is read stably. */
	regs[0x24 / 4] = 0x12345678;
	CHECK(q20pm_mpm_get_sclk_count(&mpm) == 0x12345678);

	/* Trigger: 3 sets detect and polarity, 2 detect only, 1 polarity
	 * only, 0 clears both, on the word of the interrupt. */
	regs[0x9e0 / 4] = 0;
	regs[0x9e8 / 4] = 0;
	q20pm_mpmint_set_trigger(&mpm, 33, 3);
	CHECK(regs[0x9e0 / 4 + 1] == 2);
	CHECK(regs[0x9e8 / 4 + 1] == 2);
	q20pm_mpmint_set_trigger(&mpm, 33, 2);
	CHECK(regs[0x9e0 / 4 + 1] == 2);
	CHECK(regs[0x9e8 / 4 + 1] == 0);
	q20pm_mpmint_set_trigger(&mpm, 33, 1);
	CHECK(regs[0x9e0 / 4 + 1] == 0);
	CHECK(regs[0x9e8 / 4 + 1] == 2);
	q20pm_mpmint_set_trigger(&mpm, 33, 0);
	CHECK(regs[0x9e0 / 4 + 1] == 0);
	CHECK(regs[0x9e8 / 4 + 1] == 0);

	/* Init applies the pin map: pins 0-56 trigger 3, 57-63 trigger 1,
	 * then disables and clears. */
	q20pm_mpmint_init_all(&mpm);
	CHECK(regs[0x9e0 / 4] == 0xffffffff);
	CHECK(regs[0x9e0 / 4 + 1] == 0x01ffffff);
	CHECK(regs[0x9e8 / 4] == 0xffffffff);
	CHECK(regs[0x9e8 / 4 + 1] == 0xffffffff);
	CHECK(regs[0x9d8 / 4] == 0 && regs[0x9d8 / 4 + 1] == 0);
	CHECK(regs[0x9f0 / 4] == 0xffffffff);

	/* Enabled and pending read the bit. */
	regs[0x9d8 / 4] = 0x10;
	regs[0xdf8 / 4] = 0x10;
	CHECK(q20pm_mpmint_is_enabled(&mpm, 4));
	CHECK(!q20pm_mpmint_is_enabled(&mpm, 5));
	CHECK(q20pm_mpmint_is_pending(&mpm, 4));
	regs[0xdf8 / 4] = 0;
	CHECK(!q20pm_mpmint_is_pending(&mpm, 4));

	/* GetTrigger inverts SetTrigger for all four encodings. */
	{
		uint32_t t;

		for (t = 0; t < 4; t++) {
			q20pm_mpmint_set_trigger(&mpm, 7, t);
			CHECK(q20pm_mpmint_get_trigger(&mpm, 7) == t);
		}
	}

	/* Small accessors over the pin map. */
	CHECK(q20pm_mpmint_get_number() == 64);
	CHECK(q20pm_mpmint_is_supported(0x3f));
	CHECK(!q20pm_mpmint_is_supported(0x40));
	{
		uint32_t gpio = 0;
		uint32_t pin = 0;

		CHECK(q20pm_mpmint_is_gpio(1, &gpio) && gpio == (5166u & 0xff));
		CHECK(!q20pm_mpmint_is_gpio(0, &gpio));
		CHECK(q20pm_mpmint_is_gpio_supported(5166u & 0xff, &pin) && pin == 1);
		CHECK(q20pm_mpmint_is_clear_before(0));
		CHECK(!q20pm_mpmint_is_clear_before(57));
	}

	/* Setup_interrupts programs an entry, updates the pin map and rings
	 * the doorbell unless deferred. */
	{
		const struct q20pm_mpmint_entry entry = { .pin = 57, .trigger = 2, .enable = 1 };
		unsigned int before = rings;

		CHECK(!q20pm_mpmint_is_clear_before(57));
		q20pm_mpmint_setup_interrupts(&mpm, &entry, 1, false);
		CHECK(q20pm_mpm_pins[57].trigger == 2);
		CHECK(q20pm_mpmint_is_clear_before(57));
		CHECK(q20pm_mpmint_is_enabled(&mpm, 57));
		CHECK(rings == before + 1);
		{
			const struct q20pm_mpmint_entry off = { .pin = 57, .trigger = 2, .enable = 0 };

			q20pm_mpmint_setup_interrupts(&mpm, &off, 1, true);
			CHECK(!q20pm_mpmint_is_enabled(&mpm, 57));
			CHECK(rings == before + 1);
		}
		q20pm_mpm_pins[57].trigger = 1;
	}

	/* GPIO wakeup status: a mapped GPIO enables its MPM interrupt from
	 * the pending bit, and the aggregate interrupt 64 takes detect and
	 * polarity from the last info read (block 1, trigger 2 -> 2). */
	{
		unsigned int before = rings;

		regs[0x9d8 / 4] = 0;
		regs[0x9d8 / 4 + 1] = 0;
		regs[0x9e0 / 4 + 2] = 0;
		regs[0x9e8 / 4 + 2] = 0;
		gpio_pending = 1;
		gpio_block = 1;
		gpio_trigger = 2;
		q20pm_mpmint_update_gpio_wakeup_status(&mpm, mock_gpio_info, false);
		CHECK(q20pm_mpmint_is_enabled(&mpm, 1));
		CHECK(regs[0x9e0 / 4 + 2] == 1);
		CHECK(regs[0x9e8 / 4 + 2] == 0);
		CHECK(rings == before + 1);

		/* Not pending: the interrupt is disabled; block 0 trigger 2
		 * maps to 3 (detect and polarity). */
		gpio_pending = 0;
		gpio_block = 0;
		q20pm_mpmint_update_gpio_wakeup_status(&mpm, mock_gpio_info, true);
		CHECK(!q20pm_mpmint_is_enabled(&mpm, 1));
		CHECK(regs[0x9e0 / 4 + 2] == 1);
		CHECK(regs[0x9e8 / 4 + 2] == 1);
		CHECK(rings == before + 1);
	}

	/* ISR index and trigger translation. */
	{
		uint32_t index = 0xffffffff;

		CHECK(q20pm_mpmint_isr_tbl_index(0x37, &index) && index == 0x37);
		CHECK(!q20pm_mpmint_isr_tbl_index(0x38, &index));
		CHECK(q20pm_mpmint_trigger_value(0, 0) == 0);
		CHECK(q20pm_mpmint_trigger_value(0, 1) == 1);
		CHECK(q20pm_mpmint_trigger_value(1, 0) == 2);
		CHECK(q20pm_mpmint_trigger_value(1, 1) == 3);
		CHECK(q20pm_mpmint_trigger_value(2, 0) == 4);
	}

	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return EXIT_FAILURE;
	}
	printf("mpmint_test: all checks passed\n");
	return EXIT_SUCCESS;
}
