/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/rpm_sleep.h>

#include <string.h>

void q20pm_rpm_sleep_init(struct q20pm_rpm_sleep *sleep,
			 const struct q20pm_rpm_sleep_ops *ops)
{
	memset(sleep, 0, sizeof(*sleep));
	sleep->ops = ops;
}

/* rpmsleep_begin 0x1c030. */
void q20pm_rpm_sleep_begin(struct q20pm_rpm_sleep *sleep)
{
	sleep->ops->lock();
	memset(sleep->change, 0, sizeof(sleep->change));
	sleep->request = 0;
	memset(sleep->page, 0, sizeof(sleep->page));
	sleep->ops->unlock();
}

/* rpmsleep_put_sleep 0x1c198. */
int q20pm_rpm_sleep_put(struct q20pm_rpm_sleep *sleep, uint32_t resource,
		       uint32_t size, const void *data)
{
	uint32_t offset;
	uint32_t resource_size;
	int result = -1;

	sleep->ops->lock();
	if (resource < 0x5b &&
	    q20pm_rpm_resource_offset(q20pm_rpm_offsets, resource, &offset) == 0 &&
	    q20pm_rpm_resource_size(resource, &resource_size) == 0 &&
	    size == resource_size) {
		memcpy(sleep->page + offset, data, size);
		sleep->change[resource >> 5] |= 1u << (resource & 0x1f);
		result = 0;
	}
	sleep->ops->unlock();
	return result;
}

/* rpmsleep_end 0x1c06c. */
void q20pm_rpm_sleep_end(struct q20pm_rpm_sleep *sleep)
{
	const struct q20pm_rpm_sleep_ops *ops = sleep->ops;
	uint32_t change[3];
	uint32_t request;
	uint32_t info[2] = { 0, 0 };

	ops->lock();
	if (sleep->change[0] == 0 && sleep->change[1] == 0 &&
	    sleep->change[2] == 0) {
		sleep->request = 0;
		ops->unlock();
		return;
	}
	request = ops->get_change_request(sleep->change);
	ops->set_request_parameters(0, request, sleep->change);
	ops->copy_page(sleep->page);
	ops->get_intr_info(0x13, info);
	info[1] = 0;
	ops->set_intr_info(0x13, info);
	ops->write_apcs(0x284, 0x80000);
	ops->send_msg_interrupt(0);
	/* Wait while the acknowledge bit (0x80000) is still set. */
	while ((int32_t)(ops->read_apcs(0x204) << 12) < 0)
		;
	info[1] = 1;
	ops->set_intr_info(0x13, info);
	ops->write_apcs(0x284, 0x80000);
	/*
	 * The binary clears the request word and selectors before acking them
	 * through saved pointers; whether the compiler kept the sent values in
	 * registers or the ack really reads zeros is not decidable from the
	 * decompilation.  The port acks the values that were sent.
	 */
	change[0] = sleep->change[0];
	change[1] = sleep->change[1];
	change[2] = sleep->change[2];
	sleep->request = 0;
	memset(sleep->change, 0, sizeof(sleep->change));
	ops->set_ack_parameters(0, request, change);
	ops->unlock();
}
