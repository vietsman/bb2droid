// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors
/*
 * q20-emmc-init: the first step of the ramdisk for the installation on the internal storage
 * (fork; docs/emmc-install.md). It runs as /init, before Android's own init (/init.android):
 *
 *   1. mounts a tmpfs on /dev, proc and sysfs for itself, and makes the three nodes it needs
 *      (/dev/kmsg, /dev/mmcblk0, /dev/mapper/control);
 *   2. waits for mmcblk0, checks it is the eMMC (type MMC) and reads its size;
 *   3. reads /emmc.map, the map bb10/emmc-map printed and verified on BB10, and checks it: the
 *      format and its CRC-32, user0 inside the device, the three files system, vendor and userdata, and
 *      optionally firmware (the 3 MiB firmware area: BB10's Wi-Fi, Bluetooth and GPU files), each
 *      covered by its extents from the first sector to the last, every extent inside user0, no two
 *      extents overlapping. A map slot the installer never filled is named as such;
 *   4. puts the extents of userdata, and nothing else, into the kernel's write fence
 *      (/proc/q20_emmc, CONFIG_Q20_EMMC with q20_emmc=rw) and seals it;
 *   5. creates the device-mapper devices from the extents, in this order so that they are dm-0,
 *      dm-1, dm-2 and dm-3: system and vendor read-only, userdata writable, firmware read-only;
 *      and checks that system and vendor start with an ext4 superblock;
 *   6. undoes its mounts and runs Android's init as process 1.
 * When a check fails it says so in the kernel log ("q20-emmc-init: ...") and creates nothing; it
 * still runs Android's init, which then cannot mount /system and stops, and the watchdog restarts
 * the phone into BB10.
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/dm-ioctl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

/* Defaults only: the phone reports user0 in the map's device line and the whole user area in
 * /sys/block/mmcblk0/size, and those values are what is checked and used. */
#define USER0_FIRST_DEFAULT 2883584u
#define USER0_SECTORS_DEFAULT 27652096u
#define EMMC_SECTORS_DEFAULT 30535680u
#define MAX_EXTENTS 256
#ifndef MAP_PATH
#define MAP_PATH "/emmc.map"       /* hosttest/ gives its own */
#endif
#define ANDROID_INIT "/init.android"
/* The first line of the map slot of a release's eMMC ramdisk (android/ramdisk/mk-q20-ramdisk.py
 * --emmc-map-slot), before the installer has put the phone's map in its place. */
#define MAP_SLOT_LINE "BB2DROID-EMMC-MAP-SLOT 1"
#define FIRMWARE_BYTES 3145728ull   /* the firmware area, as installer/phone/firmware.sh makes it */

/* system, vendor and userdata are required; firmware is not (Wi-Fi then stays off). */
#define N_FILES 4
#define N_REQUIRED 3
static const char *const FILES[N_FILES] = {"system", "vendor", "userdata", "firmware"};

struct extent {
    int file;
    uint32_t file_sector, emmc_sector, count;
};

static struct extent extents[MAX_EXTENTS];
static int n_extents;
static uint64_t file_bytes[N_FILES];
static unsigned long long emmc_sectors;   /* /sys/block/mmcblk0/size, 0 until it is read */
static int kmsg = -1;

static void say(const char *format, ...)
{
    char line[300];
    va_list args;
    int n;

    n = snprintf(line, sizeof(line), "<6>q20-emmc-init: ");
    va_start(args, format);
    n += vsnprintf(line + n, sizeof(line) - n, format, args);
    va_end(args);
    if (n >= (int)sizeof(line) - 1)
        n = sizeof(line) - 2;
    line[n++] = '\n';
    if (kmsg >= 0)
        (void)write(kmsg, line, n);
    (void)write(2, line + 3, n - 3);
}

/* CRC-32 of zlib, as bb10/emmc-map computes it. */
static uint32_t crc32_update(uint32_t crc, const char *text, size_t len)
{
    crc = ~crc;
    while (len--) {
        int bit;

        crc ^= (uint8_t)*text++;
        for (bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static int file_index(const char *name)
{
    int i;

    for (i = 0; i < N_FILES; i++)
        if (!strcmp(name, FILES[i]) || (!strncmp(name, FILES[i], strlen(FILES[i])) &&
                                         !strcmp(name + strlen(FILES[i]), ".img")))
            return i;
    return -1;
}

static int read_map(void)
{
    static char text[64 * 1024];
    char *line, *next;
    uint32_t crc = 0, want_crc = 0;
    unsigned long long dev_first = USER0_FIRST_DEFAULT, dev_sectors = USER0_SECTORS_DEFAULT;
    int fd, len, header = 0, device = 0, have_crc = 0, i, j;
    int seen_file[N_FILES] = {0, 0, 0, 0};

    fd = open(MAP_PATH, O_RDONLY);
    if (fd < 0) {
        say("no %s (errno %d)", MAP_PATH, errno);
        return -1;
    }
    len = read(fd, text, sizeof(text) - 1);
    close(fd);
    if (len <= 0 || len == (int)sizeof(text) - 1) {
        say("%s is empty or too long", MAP_PATH);
        return -1;
    }
    text[len] = 0;
    for (line = text; line && *line; line = next) {
        char name[32];
        unsigned long long a, b, c;
        size_t line_len;

        next = strchr(line, '\n');
        if (!next) {
            say("the last line of the map has no newline");
            return -1;
        }
        line_len = next - line + 1;
        *next++ = 0;
        if (have_crc) {
            say("a line after the crc32 line");
            return -1;
        }
        if (!strncmp(line, "crc32 ", 6)) {
            want_crc = strtoul(line + 6, NULL, 16);
            have_crc = 1;
            continue;
        }
        crc = crc32_update(crc, line, line_len - 1);
        crc = crc32_update(crc, "\n", 1);
        if (!header) {
            if (!strcmp(line, MAP_SLOT_LINE)) {
                say("the boot bundle holds an empty map slot: the installer puts this phone's map there");
                return -1;
            }
            if (strcmp(line, "BB2DROID-EMMC-MAP 1")) {
                say("not a map: %.40s", line);
                return -1;
            }
            header = 1;
        } else if (sscanf(line, "device /dev/emmc/user0 offset %llu size %llu", &a, &b) == 2) {
            if (!a || !b) {
                say("user0 in the map is %llu+%llu", a, b);
                return -1;
            }
            if (emmc_sectors && (a > emmc_sectors || b > emmc_sectors - a)) {
                say("user0 in the map is %llu+%llu, outside the %llu sectors of mmcblk0", a, b,
                    emmc_sectors);
                return -1;
            }
            dev_first = a;
            dev_sectors = b;
            device = 1;
        } else if (sscanf(line, "file %31s bytes %llu", name, &a) == 2) {
            i = file_index(name);
            if (i < 0 || seen_file[i] || !a || a % 512 || (i == 3 && a != FIRMWARE_BYTES)) {
                say("file line refused: %.60s", line);
                return -1;
            }
            seen_file[i] = 1;
            file_bytes[i] = a;
        } else if (sscanf(line, "extent %31s %llu %llu %llu", name, &a, &b, &c) == 4) {
            i = file_index(name);
            if (i < 0 || !seen_file[i] || n_extents == MAX_EXTENTS || !c ||
                b < dev_first || b >= dev_first + dev_sectors ||
                c > dev_first + dev_sectors - b || a > 0xffffffffull) {
                say("extent line refused: %.60s", line);
                return -1;
            }
            extents[n_extents].file = i;
            extents[n_extents].file_sector = a;
            extents[n_extents].emmc_sector = b;
            extents[n_extents].count = c;
            n_extents++;
        } else {
            say("unknown map line: %.60s", line);
            return -1;
        }
    }
    if (!header || !device || !have_crc || crc != want_crc) {
        say("map incomplete or crc32 wrong (%08x, the map says %08x)", crc, want_crc);
        return -1;
    }
    for (i = 0; i < N_FILES; i++) {
        uint64_t next_sector = 0;

        if (!seen_file[i]) {
            if (i >= N_REQUIRED)
                continue;
            say("the map has no %s", FILES[i]);
            return -1;
        }
        for (j = 0; j < n_extents; j++) {
            if (extents[j].file != i)
                continue;
            if (extents[j].file_sector != next_sector) {
                say("%s: extent at file sector %u, expected %llu", FILES[i], extents[j].file_sector,
                    (unsigned long long)next_sector);
                return -1;
            }
            next_sector += extents[j].count;
        }
        if (next_sector * 512 != file_bytes[i]) {
            say("%s: extents cover %llu sectors, the file has %llu bytes", FILES[i],
                (unsigned long long)next_sector, (unsigned long long)file_bytes[i]);
            return -1;
        }
    }
    for (i = 0; i < n_extents; i++)
        for (j = i + 1; j < n_extents; j++) {
            uint64_t a0 = extents[i].emmc_sector, a1 = a0 + extents[i].count;
            uint64_t b0 = extents[j].emmc_sector, b1 = b0 + extents[j].count;

            if (a0 < b1 && b0 < a1) {
                say("extents %d and %d overlap", i, j);
                return -1;
            }
        }
    say("map ok: %d extents, system %llu, vendor %llu, userdata %llu, firmware %llu bytes, crc32 %08x",
        n_extents, (unsigned long long)file_bytes[0], (unsigned long long)file_bytes[1],
        (unsigned long long)file_bytes[2], (unsigned long long)file_bytes[3], crc);
    return 0;
}

static int read_text(const char *path, char *buf, size_t size)
{
    int fd = open(path, O_RDONLY), n;

    if (fd < 0)
        return -1;
    n = read(fd, buf, size - 1);
    close(fd);
    if (n < 0)
        return -1;
    buf[n] = 0;
    return n;
}

static int wait_emmc(void)
{
    char buf[64];
    int i;

    for (i = 0; i < 200; i++) {
        if (read_text("/sys/block/mmcblk0/size", buf, sizeof(buf)) > 0)
            break;
        usleep(50000);
    }
    if (i == 200) {
        say("mmcblk0 did not appear in 10 s (q20_emmc=rw on the command line?)");
        return -1;
    }
    emmc_sectors = strtoul(buf, NULL, 10);
    if (!emmc_sectors) {
        say("mmcblk0 has no readable size (\"%s\")", buf);
        return -1;
    }
    say("mmcblk0: %llu sectors", emmc_sectors);
    if (read_text("/sys/block/mmcblk0/device/type", buf, sizeof(buf)) <= 0 || strncmp(buf, "MMC", 3)) {
        say("mmcblk0 is not an MMC card");
        return -1;
    }
    return 0;
}

/* Allow the extents of userdata in the write fence, then seal it. */
static int fence(void)
{
    char line[64], status[256];
    int fd, i, n, allowed = 0;

    fd = open("/proc/q20_emmc", O_WRONLY);
    if (fd < 0) {
        say("no /proc/q20_emmc (CONFIG_Q20_EMMC and q20_emmc=rw?)");
        return -1;
    }
    for (i = 0; i < n_extents; i++) {
        if (extents[i].file != 2)
            continue;
        n = snprintf(line, sizeof(line), "allow %u %u\n", extents[i].emmc_sector, extents[i].count);
        if (write(fd, line, n) != n) {
            say("the fence refused 'allow %u %u' (errno %d)", extents[i].emmc_sector, extents[i].count, errno);
            close(fd);
            return -1;
        }
        allowed++;
    }
    if (write(fd, "seal\n", 5) != 5) {
        say("the fence refused 'seal' (errno %d)", errno);
        close(fd);
        return -1;
    }
    close(fd);
    if (read_text("/proc/q20_emmc", status, sizeof(status)) <= 0 || !strstr(status, "mode rw") ||
        !strstr(status, "sealed 1")) {
        say("the fence is not rw and sealed: %.80s", status);
        return -1;
    }
    say("write fence: %d extents of userdata allowed, sealed", allowed);
    return 0;
}

static void dm_init(struct dm_ioctl *io, size_t size, const char *name)
{
    memset(io, 0, size);
    io->version[0] = DM_VERSION_MAJOR;
    io->version[1] = 0;
    io->version[2] = 0;
    io->data_size = size;
    io->data_start = sizeof(*io);
    snprintf(io->name, sizeof(io->name), "%s", name);
}

static int dm_create(int control, int file, int readonly)
{
    static char buf[64 * 1024];
    struct dm_ioctl *io = (struct dm_ioctl *)buf;
    size_t off = sizeof(*io);
    int i, count = 0;

    dm_init(io, sizeof(buf), FILES[file]);
    if (ioctl(control, DM_DEV_CREATE, io)) {
        say("DM_DEV_CREATE %s: errno %d", FILES[file], errno);
        return -1;
    }
    dm_init(io, sizeof(buf), FILES[file]);
    if (readonly)
        io->flags |= DM_READONLY_FLAG;
    for (i = 0; i < n_extents; i++) {
        struct dm_target_spec *spec;
        char *params;
        size_t len;

        if (extents[i].file != file)
            continue;
        if (off + sizeof(*spec) + 64 > sizeof(buf)) {
            say("table of %s too long", FILES[file]);
            return -1;
        }
        spec = (struct dm_target_spec *)(buf + off);
        spec->sector_start = extents[i].file_sector;
        spec->length = extents[i].count;
        snprintf(spec->target_type, sizeof(spec->target_type), "linear");
        params = (char *)(spec + 1);
        len = sprintf(params, "179:0 %u", extents[i].emmc_sector) + 1;
        len = (sizeof(*spec) + len + 7) & ~(size_t)7;
        spec->next = len;
        off += len;
        count++;
    }
    io->target_count = count;
    if (ioctl(control, DM_TABLE_LOAD, io)) {
        say("DM_TABLE_LOAD %s: errno %d", FILES[file], errno);
        return -1;
    }
    dm_init(io, sizeof(buf), FILES[file]);
    if (ioctl(control, DM_DEV_SUSPEND, io)) {    /* without DM_SUSPEND_FLAG: resume = activate */
        say("DM_DEV_SUSPEND (resume) %s: errno %d", FILES[file], errno);
        return -1;
    }
    say("dm %s: %d extents, %s, dev %u:%u", FILES[file], count, readonly ? "read-only" : "writable",
        major(io->dev), minor(io->dev));
    return 0;
}

/* The ext4 superblock magic (0xEF53 at byte 1080) at the start of a file, read from the eMMC. */
static int ext4_at(int file)
{
    unsigned char magic[2];
    int fd, i;

    for (i = 0; i < n_extents; i++)
        if (extents[i].file == file && extents[i].file_sector == 0)
            break;
    fd = open("/dev/mmcblk0", O_RDONLY | O_LARGEFILE);
    if (fd < 0 || i == n_extents ||
        pread64(fd, magic, 2, (off64_t)extents[i].emmc_sector * 512 + 1080) != 2) {
        if (fd >= 0)
            close(fd);
        say("%s: superblock not readable", FILES[file]);
        return -1;
    }
    close(fd);
    if (magic[0] != 0x53 || magic[1] != 0xEF) {
        say("%s: no ext4 superblock (0x%02x%02x)", FILES[file], magic[1], magic[0]);
        return -1;
    }
    return 0;
}

static int setup(void)
{
    int control;

    if (wait_emmc() || read_map() || ext4_at(0) || ext4_at(1) || fence())
        return -1;
    control = open("/dev/mapper/control", O_RDWR);
    if (control < 0) {
        say("no /dev/mapper/control (errno %d)", errno);
        return -1;
    }
    if (dm_create(control, 0, 1) || dm_create(control, 1, 1) || dm_create(control, 2, 0) ||
        (file_bytes[3] && dm_create(control, 3, 1))) {
        close(control);
        return -1;
    }
    close(control);
    return 0;
}

int main(int argc, char **argv)
{
    char *android[] = {"/init", NULL};

    (void)argc;
    (void)argv;
    mount("tmpfs", "/dev", "tmpfs", MS_NOSUID, "mode=0755");
    mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
    mount("sysfs", "/sys", "sysfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
    mkdir("/dev/mapper", 0755);
    mknod("/dev/kmsg", S_IFCHR | 0600, makedev(1, 11));
    mknod("/dev/mmcblk0", S_IFBLK | 0600, makedev(179, 0));
    mknod("/dev/mapper/control", S_IFCHR | 0600, makedev(10, 236));
    kmsg = open("/dev/kmsg", O_WRONLY);

    if (setup())
        say("FAILED: nothing set up; Android's init will not find /system");
    else
        say("system, vendor, userdata ready as dm-0, dm-1, dm-2%s",
            file_bytes[3] ? ", firmware as dm-3" : "; no firmware area (Wi-Fi stays off)");

    if (kmsg >= 0)
        close(kmsg);
    umount2("/sys", MNT_DETACH);
    umount2("/proc", MNT_DETACH);
    umount2("/dev", MNT_DETACH);
    execv(ANDROID_INIT, android);
    return 127;
}
