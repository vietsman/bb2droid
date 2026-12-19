/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#ifndef Q20PM_RPM_SLEEP_H
#define Q20PM_RPM_SLEEP_H

#include <q20pm/rpm.h>

#include <stdint.h>

/*
 * The RPM sleep transaction, ported from rpmsleep_begin 0x1c030,
 * rpmsleep_put_sleep 0x1c198 and rpmsleep_end 0x1c06c.
 *
 * A transaction stages resource values in a 0x348-byte request page,
 * marks each in a 3-word selector set, then pushes the page to the RPM,
 * rings the APCS doorbell and waits for the acknowledge bit to clear.
 */
struct q20pm_rpm_sleep;

struct q20pm_rpm_sleep_ops {
	void (*lock)(void);
	void (*unlock)(void);
	/* RPMUtil_GetChangeReqFromSet: the request word for a selector set. */
	uint32_t (*get_change_request)(const uint32_t change[3]);
	void (*set_request_parameters)(uint32_t set, uint32_t request,
				       const uint32_t change[3]);
	void (*set_ack_parameters)(uint32_t set, uint32_t ack,
				   const uint32_t change[3]);
	/* Copy the staged page to RPM message RAM + 0x600. */
	void (*copy_page)(const uint8_t *page);
	void (*get_intr_info)(uint32_t id, uint32_t *info);
	void (*set_intr_info)(uint32_t id, const uint32_t *info);
	void (*write_apcs)(uint32_t offset, uint32_t value);
	uint32_t (*read_apcs)(uint32_t offset);
	void (*send_msg_interrupt)(uint32_t set);
};

struct q20pm_rpm_sleep {
	const struct q20pm_rpm_sleep_ops *ops;
	uint8_t page[0x348];
	uint32_t change[3];
	uint32_t request;
};

void q20pm_rpm_sleep_init(struct q20pm_rpm_sleep *sleep,
			 const struct q20pm_rpm_sleep_ops *ops);

/* Clear the staged page, selectors and request word. */
void q20pm_rpm_sleep_begin(struct q20pm_rpm_sleep *sleep);

/* Stage a resource value; returns 0 or -1 when the resource or size is
 * not in the RPM tables. */
int q20pm_rpm_sleep_put(struct q20pm_rpm_sleep *sleep, uint32_t resource,
		       uint32_t size, const void *data);

/* Send the staged set (or clear the request when nothing was staged). */
void q20pm_rpm_sleep_end(struct q20pm_rpm_sleep *sleep);

#endif /* Q20PM_RPM_SLEEP_H */
