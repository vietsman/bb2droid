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

static unsigned int requested_count;
static uint32_t requested_resource[4];
static uint32_t last_change;
static uint32_t last_request_selectors[3];
static unsigned int interrupt_count;
static uint32_t ack_selectors[3];
static unsigned int ack_clear_count;

static int mock_set_resource_request(uint32_t set, uint32_t resource,
				     uint32_t size, const void *data)
{
	(void)set;
	(void)size;
	(void)data;
	requested_resource[requested_count++] = resource;
	return 0;
}

static int mock_set_request_parameters(uint32_t set, uint32_t request,
				       const uint32_t selectors[3])
{
	(void)set;
	last_change = request;
	last_request_selectors[0] = selectors[0];
	last_request_selectors[1] = selectors[1];
	last_request_selectors[2] = selectors[2];
	return 0;
}

static int mock_send_msg_interrupt(uint32_t set)
{
	(void)set;
	interrupt_count++;
	return 0;
}

static int mock_get_ack_parameters(uint32_t set, uint32_t *ack,
				   uint32_t selectors[3])
{
	(void)set;
	*ack = 0;
	selectors[0] = ack_selectors[0];
	selectors[1] = ack_selectors[1];
	selectors[2] = ack_selectors[2];
	return 0;
}

static int mock_set_ack_parameters(uint32_t set, uint32_t ack,
				   const uint32_t selectors[3])
{
	(void)set;
	(void)ack;
	(void)selectors;
	ack_clear_count++;
	return 0;
}

static const struct q20pm_rpm_wire_ops wire_ops = {
	.set_resource_request = mock_set_resource_request,
	.set_request_parameters = mock_set_request_parameters,
	.send_msg_interrupt = mock_send_msg_interrupt,
	.get_ack_parameters = mock_get_ack_parameters,
	.set_ack_parameters = mock_set_ack_parameters,
};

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

	/* The extracted offset table: resource 7 ends the 0x348-byte page,
	 * holes are 0xffff. */
	CHECK(q20pm_rpm_offsets[0] == 0x0);
	CHECK(q20pm_rpm_offsets[1] == 0x20);
	CHECK(q20pm_rpm_offsets[30] == 0x1d4);
	CHECK(q20pm_rpm_offsets[61] == 0x2cc);
	CHECK(q20pm_rpm_offsets[7] + 4 == 0x348);
	CHECK(q20pm_rpm_offsets[15] == 0xffff);
	CHECK(q20pm_rpm_offsets[85] == 0xffff);
	CHECK(q20pm_rpm_resource_offset(q20pm_rpm_offsets, 61, &value) == 0 && value == 0x2cc);
	CHECK(q20pm_rpm_resource_offset(q20pm_rpm_offsets, 15, &value) == -1);

	/* Message RAM: request, selectors, ack, ack selectors at their
	 * fixed offsets, per set. */
	{
		static uint32_t ram[5 * (Q20PM_RPM_SET_STRIDE / 4)];
		struct q20pm_rpm_message message = { .sets = ram };
		const uint32_t selectors[3] = { 0xfffefcff, 0xffffffff, 0xffffffff };

		CHECK(q20pm_rpm_set_request_parameters(&message, 0, 7, selectors) == 0);
		CHECK(ram[Q20PM_RPM_REQUEST / 4] == 7);
		CHECK(ram[Q20PM_RPM_REQUEST_SELECTORS / 4] == 0xfffefcff);
		CHECK(ram[Q20PM_RPM_REQUEST_SELECTORS / 4 + 1] == 0xffffffff);
		CHECK(ram[Q20PM_RPM_REQUEST_SELECTORS / 4 + 2] == 0xffffffff);

		CHECK(q20pm_rpm_set_ack_parameters(&message, 4, 9, selectors) == 0);
		CHECK(ram[4 * (Q20PM_RPM_SET_STRIDE / 4) + Q20PM_RPM_ACK / 4] == 9);
		CHECK(ram[4 * (Q20PM_RPM_SET_STRIDE / 4) + Q20PM_RPM_ACK_SELECTORS / 4] == 0xfffefcff);

		CHECK(q20pm_rpm_set_request_parameters(&message, 5, 7, selectors) == -1);
		CHECK(q20pm_rpm_set_ack_parameters(&message, 5, 9, selectors) == -1);
	}
	/* Wire: send walks head..tail, sets the selector bits of every
	 * resource and rings the RPM once. */
	{
		struct q20pm_rpm_node tail = { 0 };
		struct q20pm_rpm_node second = { .next = &tail, .resource = 33 };
		struct q20pm_rpm_node first = { .next = &second, .resource = 5 };
		struct q20pm_rpm_queue queue = { .head = &first, .tail = &tail };

		requested_count = 0;
		interrupt_count = 0;
		q20pm_rpm_wire_send_from_queue(&queue, &wire_ops, 0x1234);
		CHECK(requested_count == 2);
		CHECK(requested_resource[0] == 5 && requested_resource[1] == 33);
		CHECK(last_change == 0x1234);
		CHECK(last_request_selectors[0] == (1u << 5));
		CHECK(last_request_selectors[1] == (1u << 1));
		CHECK(last_request_selectors[2] == 0);
		CHECK(interrupt_count == 1);
		CHECK(first.state == Q20PM_RPM_NODE_SENT);
		CHECK(second.state == Q20PM_RPM_NODE_SENT);

		/* Collect acks resource 5 only, then resource 33, then clears
		 * the ack each time. */
		ack_selectors[0] = 1u << 5;
		ack_selectors[1] = 0;
		ack_selectors[2] = 0;
		ack_clear_count = 0;
		CHECK(q20pm_rpm_wire_collect_acknowledgements(&queue, &wire_ops) == 0);
		CHECK(first.state == Q20PM_RPM_NODE_ACKED);
		CHECK(second.state == Q20PM_RPM_NODE_SENT);
		CHECK(ack_clear_count == 1);
		ack_selectors[0] = 0;
		ack_selectors[1] = 1u << 1;
		CHECK(q20pm_rpm_wire_collect_acknowledgements(&queue, &wire_ops) == 0);
		CHECK(second.state == Q20PM_RPM_NODE_ACKED);

		/* A queued node above the ack range stops the collection. */
		second.resource = 91;
		second.state = Q20PM_RPM_NODE_SENT;
		CHECK(q20pm_rpm_wire_collect_acknowledgements(&queue, &wire_ops) == 2);
	}
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return EXIT_FAILURE;
	}
	printf("rpm_test: all checks passed\n");
	return EXIT_SUCCESS;
}
