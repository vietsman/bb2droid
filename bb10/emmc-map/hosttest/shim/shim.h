/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
/* Logic-test shim (Linux, native in a container). Force-included before the tool source. Not used
 * for the device build.
 *
 * The "eMMC partition" /dev/emmc/user0 is a sparse file. The "file system" is Linux's: when the tool
 * asks where a file lies (DCMD_FSYS_MAP_OFFSET), the shim picks a place on the fake partition and
 * copies the file's bytes there, as a file system would have stored them. /dev/emmc/uda0, the whole
 * user area, is the same file seen from the partition's true offset, so a wrong offset shows. */
#define _GNU_SOURCE
#define _LARGEFILE64_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define EOK 0
/* toolio.h's physical mapping helpers need these; emmc-map never maps anything (see shim_mmap64) */
#define NOFD (-1)
#define MAP_PHYS 0x40000000
#define PROT_NOCACHE 0x40000000
#define MS_CACHE_ONLY 0
#define DCMD_FSYS_MAP_OFFSET 0x101
#define DCMD_FSYS_PREGROW_FILE 0x102
#define DCMD_FSYS_EMODE_GET 0x103
#define DCMD_FSYS_EMODE_SET 0x104
#define DCMD_FSYS_MOUNTED_ON 0x105
#define DCMD_BLK_PARTENTRY 0x106
#define FS_BMAP_DEVICE 0x01
#define QNX6FS_EMODE_INPLACE 0x00000002

union fs_blkmap {
    struct {
        off64_t logical;
        uint32_t flags;
    } i;
    struct {
        off64_t physical;
        uint32_t nbytes;
    } o;
};

typedef struct fs_emode {
    uint32_t mask;
    uint32_t emode;
} fs_emode_t;

struct partition_entry {
    unsigned char boot_ind, beg_head, beg_sector, beg_cylinder, os_type, end_head, end_sector,
        end_cylinder;
    unsigned long part_offset, part_size;
};

#define SHIM_TRUE_OFFSET 2883584ull   /* sectors: where the fake user0 really starts */
#define SHIM_PART_SIZE 27893760ull    /* sectors (CLASSICROW; the tool has no board values) */
#define SHIM_DEVICE "/tmp/fake-user0"
static int shim_whole[256];           /* fds opened as /dev/emmc/uda0 */

static unsigned long long shim_env(const char *name, unsigned long long fallback)
{
    const char *value = getenv(name);

    return value ? strtoull(value, NULL, 0) : fallback;
}

static int shim_open(const char *path, int flags, ...)
{
    int fd, whole = 0;
    mode_t mode = 0;

    if (flags & O_CREAT) {
        va_list args;

        va_start(args, flags);
        mode = (mode_t)va_arg(args, int);
        va_end(args);
    }
    if (strcmp(path, "/dev/emmc/uda0") == 0)
        whole = 1;
    if (whole || strcmp(path, "/dev/emmc/user0") == 0) {
        if (flags & (O_WRONLY | O_RDWR))
            abort(); /* the tool never opens a device for writing */
        fd = open(SHIM_DEVICE, O_RDWR | O_CREAT, 0600);
        if (fd < 0 || ftruncate64(fd, (off64_t)(SHIM_PART_SIZE * 512)) != 0)
            abort();
        if (fd < 256)
            shim_whole[fd] = whole;
        fprintf(stderr, "[shim open %s]\n", path);
        return fd;
    }
    fd = open(path, flags, mode);
    if (fd >= 0 && fd < 256)
        shim_whole[fd] = 0;
    return fd;
}

static ssize_t shim_pread64(int fd, void *buf, size_t size, off64_t at)
{
    if (fd >= 0 && fd < 256 && shim_whole[fd]) {
        off64_t inside = at - (off64_t)(SHIM_TRUE_OFFSET * 512);

        if (inside < 0) {
            memset(buf, 0, size);
            return (ssize_t)size;
        }
        return pread64(fd, buf, size, inside);
    }
    return pread64(fd, buf, size, at);
}

static void shim_emode_path(int fd, char *path, size_t size)
{
    struct stat64 st;

    if (fstat64(fd, &st) != 0)
        abort();
    snprintf(path, size, "/tmp/fake-emode-%llu", (unsigned long long)st.st_ino);
}

/* Where the fake file system put byte <logical> of the file, and how many bytes follow there. */
static void shim_place(int fd, uint64_t logical, uint64_t size, uint64_t *physical, uint64_t *count)
{
    struct stat64 st;
    uint64_t chunk = shim_env("BB2DROID_FAKE_CHUNK", 1024 * 1024);
    uint64_t base, half, index, start;

    if (fstat64(fd, &st) != 0)
        abort();
    base = ((st.st_ino % 16) + 1) * 0x20000000ull; /* 512 MiB apart per file */
    if (getenv("BB2DROID_FAKE_FRAGMENT")) {
        /* chunks swapped in pairs: no two neighbours are adjacent on the device */
        index = logical / chunk;
        start = index * chunk;
        *physical = base + (index ^ 1) * chunk + (logical - start);
        *count = start + chunk - logical;
    } else {
        /* first half at base, second half 64 MiB further, handed out in chunks */
        half = size / 2 / 512 * 512;
        if (logical < half) {
            *physical = base + logical;
            *count = half - logical;
        } else {
            *physical = base + 0x4000000 + (logical - half);
            *count = size - logical;
        }
        if (*count > chunk)
            *count = chunk;
    }
    if (*count > size - logical)
        *count = size - logical;
}

static int shim_devctl(int fd, int dcmd, void *data, size_t n, int *info)
{
    (void)info;
    switch (dcmd) {
    case DCMD_FSYS_MOUNTED_ON:
        if (getenv("BB2DROID_FAKE_NOMOUNT"))
            return ENOTSUP;
        snprintf(data, n, "%s",
                 getenv("BB2DROID_FAKE_NODE") ? getenv("BB2DROID_FAKE_NODE") : "/dev/emmc/user0");
        return EOK;
    case DCMD_BLK_PARTENTRY: {
        struct partition_entry *entry = data;

        if (n != sizeof(*entry))
            abort();
        if (getenv("BB2DROID_FAKE_NOPARTENTRY"))
            return ENOTTY;
        entry->part_offset = shim_env("BB2DROID_FAKE_PARTOFFSET", SHIM_TRUE_OFFSET);
        entry->part_size = shim_env("BB2DROID_FAKE_PARTSIZE", SHIM_PART_SIZE);
        return EOK;
    }
    case DCMD_FSYS_EMODE_GET:
    case DCMD_FSYS_EMODE_SET: {
        char path[64];
        FILE *file;
        uint32_t value = 0;

        shim_emode_path(fd, path, sizeof(path));
        if (dcmd == DCMD_FSYS_EMODE_SET) {
            const fs_emode_t *emode = data;

            if (getenv("BB2DROID_FAKE_NOEMODE"))
                return EINVAL;
            file = fopen(path, "w");
            fprintf(file, "%u\n", emode->emode & emode->mask);
            fclose(file);
            return EOK;
        }
        file = fopen(path, "r");
        if (file) {
            if (fscanf(file, "%u", &value) != 1)
                value = 0;
            fclose(file);
        }
        *(uint32_t *)data = value;
        return EOK;
    }
    case DCMD_FSYS_PREGROW_FILE:
        if (getenv("BB2DROID_FAKE_NOSPACE"))
            return ENOSPC;
        return ftruncate64(fd, *(off64_t *)data) == 0 ? EOK : errno;
    case DCMD_FSYS_MAP_OFFSET: {
        union fs_blkmap *map = data;
        struct stat64 st;
        uint64_t logical = (uint64_t)map->i.logical, physical, count;
        static char copy[1024 * 1024];
        int device;

        if (map->i.flags != FS_BMAP_DEVICE || fstat64(fd, &st) != 0)
            abort();
        if (logical >= (uint64_t)st.st_size)
            return EINVAL;
        shim_place(fd, logical, (uint64_t)st.st_size, &physical, &count);
        /* store the file's bytes where the file system says they are */
        device = open(SHIM_DEVICE, O_RDWR | O_CREAT, 0600);
        if (device < 0 || ftruncate64(device, (off64_t)(SHIM_PART_SIZE * 512)) != 0)
            abort();
        for (uint64_t done = 0; done < count;) {
            size_t size = count - done > sizeof(copy) ? sizeof(copy) : (size_t)(count - done);

            if (pread64(fd, copy, size, (off64_t)(logical + done)) != (ssize_t)size)
                abort();
            if (getenv("BB2DROID_FAKE_CORRUPT") && logical + done == 0)
                copy[size - 1] ^= 0x5a;
            if (pwrite64(device, copy, size, (off64_t)(physical + done)) != (ssize_t)size)
                abort();
            done += size;
        }
        close(device);
        map->o.physical = (off64_t)physical + (getenv("BB2DROID_FAKE_UNALIGNED") ? 1 : 0);
        map->o.nbytes = (uint32_t)count;
        return EOK;
    }
    }
    abort();
}

static void *shim_mmap64(void *addr, size_t len, int prot, int flags, int fd, off64_t off)
{
    (void)addr, (void)len, (void)prot, (void)flags, (void)fd, (void)off;
    abort(); /* emmc-map maps no memory */
}

#define mmap64 shim_mmap64
#define open shim_open
#define pread64 shim_pread64
#define devctl shim_devctl
