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

const uint16_t q20pm_rpm_offsets[Q20PM_RPM_MAX_RESOURCE + 1] = {
	[0] = 0x0000, [1] = 0x0020, [2] = 0x0040, [3] = 0x0048, [4] = 0x004c,
	[5] = 0x0064, [6] = 0x0068, [7] = 0x0344, [8] = 0x006c, [9] = 0x0070,
	[10] = 0x0074, [11] = 0x0078, [12] = 0x007c, [13] = 0x0080,
	[14] = 0x0084, [15] = 0xffff, [16] = 0x0088, [17] = 0xffff,
	[18] = 0x008c, [19] = 0x0094, [20] = 0x00a0, [21] = 0x00a4,
	[22] = 0x00d4, [23] = 0x00dc, [24] = 0x00e8, [25] = 0x00ec,
	[26] = 0x0160, [27] = 0x0168, [28] = 0x0174, [29] = 0x0178,
	[30] = 0x01d4, [31] = 0x01dc, [32] = 0x01e4, [33] = 0x01ec,
	[34] = 0x01f4, [35] = 0x01fc, [36] = 0x0204, [37] = 0x020c,
	[38] = 0x0214, [39] = 0x021c, [40] = 0x0224, [41] = 0x022c,
	[42] = 0x0234, [43] = 0x023c, [44] = 0x0244, [45] = 0x024c,
	[46] = 0x0254, [47] = 0x025c, [48] = 0x0264, [49] = 0x026c,
	[50] = 0x0274, [51] = 0x027c, [52] = 0x0284, [53] = 0x028c,
	[54] = 0x0294, [55] = 0x029c, [56] = 0x02a4, [57] = 0x02ac,
	[58] = 0x02b4, [59] = 0x02bc, [60] = 0x02c4, [61] = 0x02cc,
	[62] = 0x02d4, [63] = 0x02dc, [64] = 0x02e4, [65] = 0x02ec,
	[66] = 0x02f4, [67] = 0x02fc, [68] = 0x0304, [69] = 0x030c,
	[70] = 0x0310, [71] = 0x0314, [72] = 0x0318, [73] = 0x031c,
	[74] = 0x0320, [75] = 0x0324, [76] = 0xffff, [77] = 0xffff,
	[78] = 0xffff, [79] = 0xffff, [80] = 0x0328, [81] = 0x0330,
	[82] = 0x0334, [83] = 0x0338, [84] = 0x033c, [85] = 0xffff,
	[86] = 0xffff, [87] = 0x0000, [88] = 0x0000, [89] = 0x0000,
	[90] = 0x0000,
};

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
