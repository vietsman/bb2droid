/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */

/*
 * The interface between the q20pmd daemon and the Q20 kernel driver.
 *
 * The kernel owns the RPM message RAM, the SPM/MPM registers and the WFI
 * callout (the drivers are changed to BB10's behaviour, not wrapped by
 * user space).  The daemon holds the policy and asks for these
 * operations; the driver performs them in the kernel's own context.
 *
 * The kernel patch installs this file as include/uapi/linux/q20pm.h.
 */
#ifndef _UAPI_LINUX_Q20PM_H
#define _UAPI_LINUX_Q20PM_H

#include <linux/ioctl.h>
#include <linux/types.h>

/* One staged RPM resource value (rpmsleep_put_sleep).  data carries at
 * most 12 bytes; the largest RPM resource is 116 bytes and is not
 * staged through this ioctl. */
struct q20pm_rpm_value {
	__u32 resource;
	__u32 size;
	__u32 data[3];
};

/* The invalidation selector words sent with rpm.handshake. */
struct q20pm_rpm_selectors {
	__u32 selector[3];
};

/* What the WFI callout may do before halting: the SPM low-power mode of
 * the core, and the shutdown flags passed to apps_shutdown. */
struct q20pm_wfi {
	__u32 core;
	__u32 spm_lpm;
	__u32 cpu;
	__u32 mode;
};

#define Q20PM_IOC_MAGIC 'Q'

/* Start a sleep transaction: clear the staged page and selectors. */
#define Q20PM_IOC_RPM_BEGIN _IO(Q20PM_IOC_MAGIC, 1)
/* Stage one resource value. */
#define Q20PM_IOC_RPM_PUT _IOW(Q20PM_IOC_MAGIC, 2, struct q20pm_rpm_value)
/* Send the staged set, ring APCS and wait for the acknowledge. */
#define Q20PM_IOC_RPM_END _IO(Q20PM_IOC_MAGIC, 3)
/* Arm the RPM relative timed trigger (sclk ticks). */
#define Q20PM_IOC_TIMED_TRIGGER _IOW(Q20PM_IOC_MAGIC, 4, __u32)
/* Program the SPM mode of a core and halt it (returns on wakeup). */
#define Q20PM_IOC_WFI _IOW(Q20PM_IOC_MAGIC, 5, struct q20pm_wfi)
/* Read the MPM timer (sclk). */
#define Q20PM_IOC_SCLK _IOR(Q20PM_IOC_MAGIC, 6, __u32)

#define Q20PM_IOC_MAXNR 6

#endif /* _UAPI_LINUX_Q20PM_H */
