/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/rpm.h>

#include <stddef.h>

void q20pm_rpm_set_resource_ind(uint32_t resource, uint32_t selectors[3])
{
	selectors[resource >> 5] |= 1u << (resource & 0x1f);
}

void q20pm_rpm_wire_send_from_queue(struct q20pm_rpm_queue *queue,
				   const struct q20pm_rpm_wire_ops *ops,
				   uint32_t change_request)
{
	uint32_t selectors[3] = { 0, 0, 0 };
	struct q20pm_rpm_node *node = queue->head;

	while (node != queue->tail) {
		ops->set_resource_request(0, node->resource, node->size,
					  node->data);
		q20pm_rpm_set_resource_ind(node->resource, selectors);
		node->state = Q20PM_RPM_NODE_SENT;
		node = node->next;
	}
	ops->set_request_parameters(0, change_request, selectors);
	ops->send_msg_interrupt(0);
}

int q20pm_rpm_wire_collect_acknowledgements(struct q20pm_rpm_queue *queue,
					   const struct q20pm_rpm_wire_ops *ops)
{
	uint32_t ack = 0;
	uint32_t selectors[3] = { 0, 0, 0 };
	struct q20pm_rpm_node *node;

	if (ops->get_ack_parameters(0, &ack, selectors) != 0)
		return -1;
	for (node = queue->head; node != queue->tail; node = node->next) {
		if (node->state != Q20PM_RPM_NODE_SENT)
			continue;
		if (node->resource > 90)
			return 2;
		if ((selectors[node->resource / 32] &
		     (1u << (node->resource % 32))) != 0)
			node->state = Q20PM_RPM_NODE_ACKED;
	}
	ack = 0;
	selectors[0] = 0;
	selectors[1] = 0;
	selectors[2] = 0;
	if (ops->set_ack_parameters(0, ack, selectors) != 0)
		return -1;
	return 0;
}
