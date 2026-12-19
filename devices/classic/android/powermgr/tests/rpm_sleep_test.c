/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/rpm_sleep.h>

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

static unsigned int locks;
static unsigned int unlocks;
static uint32_t last_request;
static uint32_t last_change[3];
static uint32_t last_ack;
static uint32_t last_ack_change[3];
static uint8_t copied_page[0x348];
static unsigned int copies;
static uint32_t last_apcs_offset;
static uint32_t last_apcs_value;
static unsigned int apcs_writes;
static unsigned int interrupts;
static uint32_t apcs_script[4];
static size_t apcs_script_len;
static size_t apcs_reads;
static unsigned int intr_sets;

static void mock_lock(void) { locks++; }
static void mock_unlock(void) { unlocks++; }

static uint32_t mock_change_request(const uint32_t change[3])
{
	return 0x100 | change[0] | change[1] | change[2];
}

static void mock_set_request(uint32_t set, uint32_t request, const uint32_t change[3])
{
	(void)set;
	last_request = request;
	last_change[0] = change[0];
	last_change[1] = change[1];
	last_change[2] = change[2];
}

static void mock_set_ack(uint32_t set, uint32_t ack, const uint32_t change[3])
{
	(void)set;
	last_ack = ack;
	last_ack_change[0] = change[0];
	last_ack_change[1] = change[1];
	last_ack_change[2] = change[2];
}

static void mock_copy_page(const uint8_t *page)
{
	memcpy(copied_page, page, sizeof(copied_page));
	copies++;
}

static void mock_get_intr(uint32_t id, uint32_t *info)
{
	(void)id;
	info[0] = 0;
	info[1] = 0;
}

static void mock_set_intr(uint32_t id, const uint32_t *info)
{
	(void)id;
	(void)info;
	intr_sets++;
}

static void mock_write_apcs(uint32_t offset, uint32_t value)
{
	last_apcs_offset = offset;
	last_apcs_value = value;
	apcs_writes++;
}

static uint32_t mock_read_apcs(uint32_t offset)
{
	(void)offset;
	if (apcs_reads < apcs_script_len)
		return apcs_script[apcs_reads++];
	return 0;
}

static void mock_send_msg(uint32_t set)
{
	(void)set;
	interrupts++;
}

static const struct q20pm_rpm_sleep_ops ops = {
	.lock = mock_lock,
	.unlock = mock_unlock,
	.get_change_request = mock_change_request,
	.set_request_parameters = mock_set_request,
	.set_ack_parameters = mock_set_ack,
	.copy_page = mock_copy_page,
	.get_intr_info = mock_get_intr,
	.set_intr_info = mock_set_intr,
	.write_apcs = mock_write_apcs,
	.read_apcs = mock_read_apcs,
	.send_msg_interrupt = mock_send_msg,
};

int main(void)
{
	static struct q20pm_rpm_sleep sleep;
	uint32_t data[2] = { 0x0092b128, 0x069323e8 };

	q20pm_rpm_sleep_init(&sleep, &ops);
	q20pm_rpm_sleep_begin(&sleep);
	CHECK(sleep.request == 0 && sleep.change[0] == 0 && sleep.change[1] == 0 && sleep.change[2] == 0);

	/* Staging a resource copies it at its extracted offset and sets its
	 * selector bit; resource 61 is at 0x2cc, bit 29 of word 1. */
	CHECK(q20pm_rpm_sleep_put(&sleep, 61, sizeof(data), data) == 0);
	CHECK(sleep.page[0x2cc] == 0x28 && sleep.page[0x2cd] == 0xb1);
	CHECK(sleep.change[1] == (1u << 29));
	CHECK(sleep.change[0] == 0 && sleep.change[2] == 0);

	/* Wrong size or an unmapped resource stages nothing. */
	CHECK(q20pm_rpm_sleep_put(&sleep, 61, 4, data) == -1);
	CHECK(q20pm_rpm_sleep_put(&sleep, 15, sizeof(data), data) == -1);
	CHECK(sleep.change[1] == (1u << 29));

	/* Ending the transaction sends the set, waits out the ack bit and
	 * clears the selector set. */
	apcs_script[0] = 0x80000; /* still acknowledged */
	apcs_script[1] = 0;
	apcs_script_len = 2;
	apcs_reads = 0;
	q20pm_rpm_sleep_end(&sleep);
	CHECK(last_request == (0x100 | (1u << 29)));
	CHECK(last_change[1] == (1u << 29));
	CHECK(copies == 1 && memcmp(copied_page, sleep.page, sizeof(copied_page)) == 0);
	CHECK(copied_page[0x2cc] == 0x28);
	CHECK(apcs_writes == 2 && last_apcs_offset == 0x284 && last_apcs_value == 0x80000);
	CHECK(interrupts == 1);
	CHECK(apcs_reads == 2);
	CHECK(last_ack == last_request);
	CHECK(last_ack_change[1] == (1u << 29));
	CHECK(sleep.request == 0 && sleep.change[0] == 0 && sleep.change[1] == 0 && sleep.change[2] == 0);
	CHECK(intr_sets == 2);
	CHECK(locks == unlocks);

	/* An empty set only clears the request word. */
	{
		unsigned int copies_before = copies;
		unsigned int interrupts_before = interrupts;

		q20pm_rpm_sleep_begin(&sleep);
		q20pm_rpm_sleep_end(&sleep);
		CHECK(copies == copies_before);
		CHECK(interrupts == interrupts_before);
		CHECK(sleep.request == 0);
	}

	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return EXIT_FAILURE;
	}
	printf("rpm_sleep_test: all checks passed\n");
	return EXIT_SUCCESS;
}
