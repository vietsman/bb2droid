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

/* Returns 0 and the offset, or -1 for an unknown resource. */
int q20pm_rpm_resource_offset(const uint16_t *offsets, uint32_t resource,
			      uint32_t *offset);

/* Returns 0 and the size, or -1 for an unknown resource. */
int q20pm_rpm_resource_size(uint32_t resource, uint32_t *size);

#endif /* Q20PM_RPM_H */
