/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/platform.h>

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static int failures;

#define CHECK(cond)                                                          \
	do {                                                                  \
		if (!(cond)) {                                                  \
			fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__,   \
				__LINE__, #cond);                                 \
			failures++;                                             \
		}                                                             \
	} while (0)

int main(void)
{
	/* Exact floor conversion at 32.768 kHz. */
	CHECK(q20pm_ns_to_sclk(0) == 0);
	CHECK(q20pm_ns_to_sclk(1000000000ull) == 32768);
	CHECK(q20pm_ns_to_sclk(500000000ull) == 16384);
	CHECK(q20pm_ns_to_sclk(30518) == 1);        /* 30.518 us per tick */
	CHECK(q20pm_ns_to_sclk(30517) == 0);
	CHECK(q20pm_ns_to_sclk(61035) == 1);        /* just short of 2 ticks */
	CHECK(q20pm_ns_to_sclk(61036) == 2);        /* 2 ticks from 61.036 us */
	/* Ten seconds: 327680 ticks, wraps to the low 32 bits. */
	CHECK(q20pm_ns_to_sclk(10000000000ull) == 327680);
	/* One hour. */
	CHECK(q20pm_ns_to_sclk(3600000000000ull) == (uint32_t)(117964800ull));

	/* The live tick advances. */
	{
		q20pm_tick_t first = q20pm_android_timetick();
		q20pm_tick_t second = q20pm_android_timetick();

		CHECK(second >= first);
	}

	/* MMIO of a host file stands in for /dev/mem: the mapping and the
	 * word accesses work on any regular file. */
	{
		struct q20pm_mmio mmio;
		char template_path[] = "/tmp/q20pm_mmio_XXXXXX";
		int fd = mkstemp(template_path);
		uint32_t words[8] = { 0x11111111, 0x22222222, 0x33333333, 0x44444444,
				     0x55555555, 0x66666666, 0x77777777, 0x88888888 };

		CHECK(fd >= 0);
		CHECK(write(fd, words, sizeof(words)) == (ssize_t)sizeof(words));
		close(fd);
		CHECK(q20pm_mmio_open(&mmio, template_path, 0, sizeof(words)) == 0);
		CHECK(q20pm_mmio_read(&mmio, 0) == 0x11111111);
		CHECK(q20pm_mmio_read(&mmio, 12) == 0x44444444);
		q20pm_mmio_write(&mmio, 8, 0xaabbccdd);
		CHECK(q20pm_mmio_read(&mmio, 8) == 0xaabbccdd);
		q20pm_mmio_close(&mmio);
		unlink(template_path);
	}

	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return EXIT_FAILURE;
	}
	printf("platform_test: all checks passed\n");
	return EXIT_SUCCESS;
}
