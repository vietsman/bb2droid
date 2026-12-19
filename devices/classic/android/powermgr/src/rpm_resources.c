/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/rpm.h>

#include <stddef.h>

int q20pm_rpm_resource_offset(const uint16_t *offsets, uint32_t resource,
			      uint32_t *offset)
{
	uint16_t value;

	if (resource > Q20PM_RPM_MAX_RESOURCE)
		return -1;
	value = offsets[resource];
	if (value == 0xffff)
		return -1;
	*offset = value;
	return 0;
}

/* RPM_GetResourceSize 0x31ff4; 0 marks a resource the switch rejects. */
static const uint8_t resource_sizes[Q20PM_RPM_MAX_RESOURCE + 1] = {
	[0] = 32,
	[1] = 12,
	[2] = 8,
	[3] = 4,
	[4] = 24,
	[5] = 4, [6] = 4, [7] = 4, [8] = 4, [9] = 4, [10] = 4,
	[11] = 4, [12] = 4, [13] = 4, [14] = 4,
	[16] = 4,
	[18] = 8,
	[19] = 12,
	[20] = 4,
	[21] = 48,
	[22] = 8,
	[23] = 12,
	[24] = 4,
	[25] = 116,
	[26] = 8,
	[27] = 12,
	[28] = 4,
	[29] = 92,
	[30] = 8, [31] = 8, [32] = 8, [33] = 8, [34] = 8, [35] = 8,
	[36] = 8, [37] = 8, [38] = 8, [39] = 8, [40] = 8, [41] = 8,
	[42] = 8, [43] = 8, [44] = 8, [45] = 8, [46] = 8, [47] = 8,
	[48] = 8, [49] = 8, [50] = 8, [51] = 8, [52] = 8, [53] = 8,
	[54] = 8, [55] = 8, [56] = 8, [57] = 8, [58] = 8, [59] = 8,
	[60] = 8, [61] = 8, [62] = 8, [63] = 8, [64] = 8, [65] = 8,
	[66] = 8, [67] = 8, [68] = 8,
	[69] = 4, [70] = 4, [71] = 4, [72] = 4, [73] = 4, [74] = 4,
	[75] = 4,
	[80] = 8,
	[81] = 4, [82] = 4, [83] = 4,
	[84] = 8,
};

int q20pm_rpm_resource_size(uint32_t resource, uint32_t *size)
{
	if (resource > Q20PM_RPM_MAX_RESOURCE || resource_sizes[resource] == 0)
		return -1;
	*size = resource_sizes[resource];
	return 0;
}

/*
 * RPMMessageRAM.c sub_316d8: word copy with readback verification.  The
 * binary aborts on a mismatch; the port reports it.
 */
static int verified_copy(volatile uint32_t *dest, const uint32_t *source,
			 size_t words)
{
	size_t i;

	for (i = 0; i < words; i++) {
		dest[i] = source[i];
		if (dest[i] != source[i])
			return -1;
	}
	return 0;
}

int q20pm_rpm_set_request_parameters(struct q20pm_rpm_message *message,
				     uint32_t set, uint32_t request,
				     const uint32_t selectors[3])
{
	volatile uint32_t *base;

	if (set > Q20PM_RPM_MAX_SET)
		return -1;
	base = message->sets + set * (Q20PM_RPM_SET_STRIDE / 4);
	base[Q20PM_RPM_REQUEST / 4] = request;
	return verified_copy(base + Q20PM_RPM_REQUEST_SELECTORS / 4, selectors, 3);
}

int q20pm_rpm_set_ack_parameters(struct q20pm_rpm_message *message,
				uint32_t set, uint32_t ack,
				const uint32_t selectors[3])
{
	volatile uint32_t *base;

	if (set > Q20PM_RPM_MAX_SET)
		return -1;
	base = message->sets + set * (Q20PM_RPM_SET_STRIDE / 4);
	base[Q20PM_RPM_ACK / 4] = ack;
	if (base[Q20PM_RPM_ACK / 4] != ack)
		return -1;
	return verified_copy(base + Q20PM_RPM_ACK_SELECTORS / 4, selectors, 3);
}
