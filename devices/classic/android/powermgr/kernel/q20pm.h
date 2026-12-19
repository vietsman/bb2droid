/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright The bb2droid Authors */
#ifndef _LINUX_Q20PM_H
#define _LINUX_Q20PM_H

#include <linux/ioctl.h>
#include <linux/types.h>

/*
 * The interface of the BB10 power manager's hardware service.
 *
 * BB10's power manager owns the sleep policy and writes its votes into
 * the RPM message page itself.  On Android the kernel owns that page, so
 * /dev/q20pm offers the policy the one operation it cannot do itself:
 * placing a resource vote through the kernel's RPM driver.
 *
 * This is the final interface; the kernel patch installs it as
 * include/linux/q20pm.h (the 3.4 tree has no include/uapi split).
 */

/* One RPM resource vote, the id and value msm_rpm_set() takes. */
struct q20pm_rpm_pair {
	__u32 id;
	__u32 value;
};

#define Q20PM_IOC_MAGIC 'Q'

/* Place a vote in the RPM sleep set, BB10's sleep context. */
#define Q20PM_IOC_RPM_SET _IOW(Q20PM_IOC_MAGIC, 1, struct q20pm_rpm_pair)
/* Place a vote in the active set. */
#define Q20PM_IOC_RPM_SET_ACTIVE _IOW(Q20PM_IOC_MAGIC, 2, struct q20pm_rpm_pair)

#define Q20PM_IOC_MAXNR 2

#endif /* _LINUX_Q20PM_H */
