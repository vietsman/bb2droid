/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#ifndef Q20PM_PLATFORM_H
#define Q20PM_PLATFORM_H

#include <q20pm/lpr.h>

#include <stddef.h>
#include <stdint.h>

/*
 * The Android side of the port: mapping hardware blocks and reading the
 * MPM time base.  BB10 reaches the same registers through
 * mmap_device_memory(); Android does it through /dev/mem.
 */

struct q20pm_mmio {
	int fd;
	volatile uint32_t *base;
	size_t size;
};

/* Map phys..phys+size of path (normally /dev/mem); returns 0 or -1. */
int q20pm_mmio_open(struct q20pm_mmio *mmio, const char *path, uintptr_t phys,
		   size_t size);
uint32_t q20pm_mmio_read(const struct q20pm_mmio *mmio, size_t offset);
void q20pm_mmio_write(const struct q20pm_mmio *mmio, size_t offset,
		     uint32_t value);
void q20pm_mmio_close(struct q20pm_mmio *mmio);

/*
 * The MPM timer runs at 32.768 kHz ("sclk"); the kernel's time base is
 * nanoseconds.  q20pm_ns_to_sclk is the exact floor conversion, split to
 * avoid 64-bit overflow.
 */
uint32_t q20pm_ns_to_sclk(uint64_t ns);

/* Current time in sclk ticks (CLOCK_BOOTTIME where available). */
q20pm_tick_t q20pm_android_timetick(void);

#endif /* Q20PM_PLATFORM_H */
