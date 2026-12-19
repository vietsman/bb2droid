/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
#include <q20pm/platform.h>

#include <fcntl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

int q20pm_mmio_open(struct q20pm_mmio *mmio, const char *path, uintptr_t phys,
		   size_t size)
{
	void *mapped;
	long page = sysconf(_SC_PAGESIZE);
	uintptr_t aligned = phys & ~((uintptr_t)page - 1);
	size_t delta = (size_t)(phys - aligned);

	mmio->fd = open(path, O_RDWR | O_SYNC);
	if (mmio->fd < 0)
		return -1;
	mapped = mmap(NULL, size + delta, PROT_READ | PROT_WRITE, MAP_SHARED,
		      mmio->fd, (off_t)aligned);
	if (mapped == MAP_FAILED) {
		close(mmio->fd);
		mmio->fd = -1;
		return -1;
	}
	mmio->base = (volatile uint32_t *)((char *)mapped + delta);
	mmio->size = size;
	return 0;
}

uint32_t q20pm_mmio_read(const struct q20pm_mmio *mmio, size_t offset)
{
	return mmio->base[offset / 4];
}

void q20pm_mmio_write(const struct q20pm_mmio *mmio, size_t offset,
		      uint32_t value)
{
	mmio->base[offset / 4] = value;
}

void q20pm_mmio_close(struct q20pm_mmio *mmio)
{
	if (mmio->fd >= 0) {
		munmap((void *)((uintptr_t)mmio->base & ~(uintptr_t)(sysconf(_SC_PAGESIZE) - 1)),
		       mmio->size + (uintptr_t)mmio->base % (uintptr_t)sysconf(_SC_PAGESIZE));
		close(mmio->fd);
		mmio->fd = -1;
	}
}

uint32_t q20pm_ns_to_sclk(uint64_t ns)
{
	uint64_t seconds = ns / 1000000000ull;
	uint64_t remainder = ns % 1000000000ull;
	/* floor(ns * 32768 / 1e9), split so nothing overflows. */
	uint64_t ticks = seconds * 32768ull + (remainder * 32768ull) / 1000000000ull;

	return (uint32_t)ticks;
}

q20pm_tick_t q20pm_android_timetick(void)
{
	struct timespec now;

#ifdef CLOCK_BOOTTIME
	clock_gettime(CLOCK_BOOTTIME, &now);
#else
	clock_gettime(CLOCK_MONOTONIC, &now);
#endif
	return q20pm_ns_to_sclk((uint64_t)now.tv_sec * 1000000000ull +
				(uint64_t)now.tv_nsec);
}
