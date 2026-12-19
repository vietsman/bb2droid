/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#ifndef Q20PM_RPM_H
#define Q20PM_RPM_H

#include <stdint.h>

/*
 * RPM resource table accessors, ported from powermgr_asic_8960.so
 * (IDA addresses).
 *
 * RPM_GetResourceOffset 0x31f8c reads a static uint16 table of offsets
 * indexed by resource id; that table is data and is not reproduced here,
 * so the caller supplies it.  RPM_GetResourceSize 0x31ff4 encodes every
 * size in a switch, ported exactly.
 */

#define Q20PM_RPM_MAX_RESOURCE 0x5au

/*
 * The resource offset table (off_41778, vaddr 0x44122), read from the
 * binary's data segment: uint16 offsets into the 0x348-byte request page,
 * 0xffff for a resource the RPM does not expose.  Resource 7 sits at the
 * end of the page (0x344 + 4 = 0x348).
 */
extern const uint16_t q20pm_rpm_offsets[Q20PM_RPM_MAX_RESOURCE + 1];

/* Returns 0 and the offset, or -1 for an unknown resource. */
int q20pm_rpm_resource_offset(const uint16_t *offsets, uint32_t resource,
			      uint32_t *offset);

/* Returns 0 and the size, or -1 for an unknown resource. */
int q20pm_rpm_resource_size(uint32_t resource, uint32_t *size);

/*
 * RPM message RAM, ported from RPM_SetRequestParameters 0x31938 and
 * RPM_SetAckParameters 0x31bcc.  Five sets of 2560 bytes each; the
 * writes are read back and verified (RPMMessageRAM.c sub_316d8).
 */
#define Q20PM_RPM_SET_STRIDE 2560u
#define Q20PM_RPM_MAX_SET 4u
#define Q20PM_RPM_REQUEST 0x40cu
#define Q20PM_RPM_REQUEST_SELECTORS 0x42cu
#define Q20PM_RPM_ACK 0x43cu
#define Q20PM_RPM_ACK_SELECTORS 0x45cu

struct q20pm_rpm_message {
	volatile uint32_t *sets; /* start of set 0 */
};

/* Return 0 on success, -1 for an unknown set or a failed readback. */
int q20pm_rpm_set_request_parameters(struct q20pm_rpm_message *message,
				     uint32_t set, uint32_t request,
				     const uint32_t selectors[3]);
int q20pm_rpm_set_ack_parameters(struct q20pm_rpm_message *message,
				uint32_t set, uint32_t ack,
				const uint32_t selectors[3]);

/*
 * RPM message queue, ported from RPM_Wire_SendFromQueue 0x3148c and
 * RPM_Wire_CollectAcknowledgements 0x31510.
 *
 * Nodes are queued between head and tail; send marks them state 1 and
 * rings the RPM, collect turns them state 2 once the RPM's ack
 * selectors cover their resource, then clears the ack.
 */
enum q20pm_rpm_node_state {
	Q20PM_RPM_NODE_PENDING = 0,
	Q20PM_RPM_NODE_SENT = 1,
	Q20PM_RPM_NODE_ACKED = 2,
};

struct q20pm_rpm_node {
	struct q20pm_rpm_node *next; /* [0] */
	uint32_t state;             /* [1] */
	uint32_t set;               /* [4] */
	uint32_t resource;          /* [5] */
	uint32_t size;              /* [6] */
	const void *data;           /* [8] */
};

struct q20pm_rpm_queue {
	struct q20pm_rpm_node *head; /* +0x10 */
	struct q20pm_rpm_node *tail; /* +0x14 */
};

struct q20pm_rpm_wire_ops {
	int (*set_resource_request)(uint32_t set, uint32_t resource,
				    uint32_t size, const void *data);
	int (*set_request_parameters)(uint32_t set, uint32_t request,
				      const uint32_t selectors[3]);
	int (*send_msg_interrupt)(uint32_t set);
	int (*get_ack_parameters)(uint32_t set, uint32_t *ack,
				  uint32_t selectors[3]);
	int (*set_ack_parameters)(uint32_t set, uint32_t ack,
				  const uint32_t selectors[3]);
};

/* RPMUtil_SetResourceInd: set the resource's bit in the selector words. */
void q20pm_rpm_set_resource_ind(uint32_t resource, uint32_t selectors[3]);

void q20pm_rpm_wire_send_from_queue(struct q20pm_rpm_queue *queue,
				   const struct q20pm_rpm_wire_ops *ops,
				   uint32_t change_request);

/* Returns 0 when the ack was collected and cleared, 2 when a queued node
 * names an out-of-range resource, -1 when the RPM ack could not be read
 * or written. */
int q20pm_rpm_wire_collect_acknowledgements(struct q20pm_rpm_queue *queue,
					   const struct q20pm_rpm_wire_ops *ops);

#endif /* Q20PM_RPM_H */
