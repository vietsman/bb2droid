/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/rpm.h>

#include <stdio.h>
#include <stdlib.h>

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
	static const uint16_t offsets[Q20PM_RPM_MAX_RESOURCE + 1] = {
		[0] = 0x0000, [1] = 0x0020, [2] = 0xffff, [30] = 0x0140,
		[61] = 0x0200,
	};
	uint32_t value = 0;

	/* Offset accessor: a sentinel entry and an out-of-range id fail. */
	CHECK(q20pm_rpm_resource_offset(offsets, 0, &value) == 0 && value == 0x0);
	CHECK(q20pm_rpm_resource_offset(offsets, 1, &value) == 0 && value == 0x20);
	CHECK(q20pm_rpm_resource_offset(offsets, 2, &value) == -1);
	CHECK(q20pm_rpm_resource_offset(offsets, 30, &value) == 0 && value == 0x140);
	CHECK(q20pm_rpm_resource_offset(offsets, 61, &value) == 0 && value == 0x200);
	CHECK(q20pm_rpm_resource_offset(offsets, 0x5b, &value) == -1);

	/* Size accessor, sampled across the switch and its default. */
	CHECK(q20pm_rpm_resource_size(0, &value) == 0 && value == 32);
	CHECK(q20pm_rpm_resource_size(1, &value) == 0 && value == 12);
	CHECK(q20pm_rpm_resource_size(19, &value) == 0 && value == 12);
	CHECK(q20pm_rpm_resource_size(21, &value) == 0 && value == 48);
	CHECK(q20pm_rpm_resource_size(25, &value) == 0 && value == 116);
	CHECK(q20pm_rpm_resource_size(29, &value) == 0 && value == 92);
	CHECK(q20pm_rpm_resource_size(30, &value) == 0 && value == 8);
	CHECK(q20pm_rpm_resource_size(61, &value) == 0 && value == 8);
	CHECK(q20pm_rpm_resource_size(68, &value) == 0 && value == 8);
	CHECK(q20pm_rpm_resource_size(69, &value) == 0 && value == 4);
	CHECK(q20pm_rpm_resource_size(84, &value) == 0 && value == 8);
	CHECK(q20pm_rpm_resource_size(15, &value) == -1);
	CHECK(q20pm_rpm_resource_size(17, &value) == -1);
	CHECK(q20pm_rpm_resource_size(76, &value) == -1);
	CHECK(q20pm_rpm_resource_size(79, &value) == -1);
	CHECK(q20pm_rpm_resource_size(85, &value) == -1);
	CHECK(q20pm_rpm_resource_size(0x5b, &value) == -1);
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return EXIT_FAILURE;
	}
	printf("rpm_test: all checks passed\n");
	return EXIT_SUCCESS;
}
