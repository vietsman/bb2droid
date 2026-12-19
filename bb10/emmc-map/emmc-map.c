/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright The bb2droid Authors */
/*
 * emmc-map: where do bb2droid's image files lie on the eMMC, and is that true?
 * A BB10 (QNX armle-v7) command-line tool for the eMMC installation (docs/emmc-install.md).
 *
 *   emmc-map [-l logfile] prepare <file> <bytes>   create the file, no copy-on-write, full size
 *   emmc-map [-l logfile] map <file>...            print the extent map of the files
 *   emmc-map [-l logfile] verify <file>...         map them, then read every extent back, from
 *                                                  the partition node and from the whole user
 *                                                  area at the absolute sector, and compare both
 *                                                  with the file
 *   emmc-map [-l logfile] space <folder>           free bytes of the file system
 *   --sample <bytes> before "verify" compares only the first and the last <bytes> of every extent
 *   (the position of each extent, without reading all of it); the verdict is then "map sampled".
 *   --offset <sectors> before the command gives the partition's first sector when the driver
 *   does not report it; "verify" proves it like everything else.
 *
 * The eMMC partition table is RIM's own format (docs/research/emmc.md), so the partition offset
 * the driver reports is not taken on trust: "verify" reads every extent at the absolute sector
 * of the whole user area node as well. Only a verified map may be used to boot.
 *
 * It never writes to a device. "prepare" creates a file through the file system and grows it
 * (DCMD_FSYS_PREGROW_FILE) without writing data; the raw partition node is only ever opened
 * O_RDONLY, and nothing in the program can write to it (build.sh checks the imports and call
 * sites of the linked image).
 *
 * The map lines, printed between "MAP BEGIN" and "MAP END" on stdout:
 *   BB2DROID-EMMC-MAP 1
 *   device <node> offset <first sector of the partition on the eMMC> size <sectors>
 *   file <name> bytes <size> inplace <0|1>
 *   extent <name> <file sector> <eMMC sector> <sectors>
 *   crc32 <8 hex digits over the lines above, each with its newline>
 * Sectors are 512 bytes. "eMMC sector" is absolute: the partition's offset plus the position
 * inside the partition.
 */
#include <devctl.h>
#include <sys/dcmd_blk.h>
#include <sys/disk.h>
#include <sys/fs_qnx6.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#include "../common/toolio.h"

#define SECTOR 512u
#define MAX_EXTENTS 4096
#define MAX_FILES 8
#define CHUNK (1024u * 1024u)
#define REQUIRED_NODE "/dev/emmc/user0"
/* O_LARGEFILE: without it QNX refuses files and offsets past 2 GiB (EFBIG; seen on the phone). */
#define RD_FLAGS (O_RDONLY | O_LARGEFILE)
#define WHOLE_NODE "/dev/emmc/uda0"

struct extent {
    uint64_t file_off;  /* bytes */
    uint64_t dev_off;   /* bytes, inside the partition */
    uint64_t len;       /* bytes */
};

struct file_map {
    const char *path;
    const char *name;
    uint64_t size;
    int inplace;
    int count;
    struct extent ext[MAX_EXTENTS];
};

static struct file_map maps[MAX_FILES];
static char node[256];
static uint64_t part_offset, part_size; /* sectors */
static uint64_t offset_given;          /* sectors, from --offset; 0: ask the driver */
static uint64_t sample_bytes;          /* from --sample: verify only the first and last bytes of each extent */

/* CRC-32 (IEEE 802.3, as zlib.crc32), bitwise: small and enough for a few kilobytes. */
static uint32_t crc_update(uint32_t crc, const char *text)
{
    crc = ~crc;
    for (; *text; text++) {
        int bit;

        crc ^= (uint8_t)*text;
        for (bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static uint32_t map_crc;

__attribute__((format(printf, 1, 2)))
static void map_line(const char *format, ...)
{
    char line[256];
    va_list args;

    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    map_crc = crc_update(map_crc, line);
    out("%s", line);
}

static const char *base_name(const char *path)
{
    const char *slash = strrchr(path, '/');

    return slash ? slash + 1 : path;
}

/* The file system holding fd must be the one on REQUIRED_NODE, the same for every file. */
static int check_node(int fd)
{
    char mounted[256];
    int rc;

    memset(mounted, 0, sizeof(mounted));
    rc = devctl(fd, DCMD_FSYS_MOUNTED_ON, mounted, sizeof(mounted), NULL);
    if (rc != EOK) {
        out("EMMCMAP mounted-on failed errno=%d(%s)\n", rc, strerror(rc));
        return 2;
    }
    mounted[sizeof(mounted) - 1] = 0;
    if (node[0] == 0) {
        snprintf(node, sizeof(node), "%s", mounted);
    } else if (strcmp(node, mounted) != 0) {
        out("EMMCMAP refused: files on different devices (%s, %s)\n", node, mounted);
        return 6;
    }
    if (strcmp(node, REQUIRED_NODE) != 0) {
        out("EMMCMAP refused: the file system is on %s, not %s\n", node, REQUIRED_NODE);
        return 6;
    }
    return 0;
}

/* Where the partition starts on the eMMC and how long it is, once. */
static int geometry(void)
{
    struct partition_entry entry;
    int dev, rc;

    if (part_size)
        return 0;
    dev = open(node, RD_FLAGS);
    if (dev < 0) {
        out("EMMCMAP open %s failed errno=%d(%s)\n", node, errno, strerror(errno));
        return 2;
    }
    memset(&entry, 0, sizeof(entry));
    rc = devctl(dev, DCMD_BLK_PARTENTRY, &entry, sizeof(entry), NULL);
    if (rc == EOK) {
        part_offset = entry.part_offset;
        part_size = entry.part_size;
        out("EMMCMAP partentry offset=%llu size=%llu\n", (unsigned long long)part_offset,
            (unsigned long long)part_size);
    } else {
        out("EMMCMAP partentry failed errno=%d(%s)\n", rc, strerror(rc));
        part_offset = part_size = 0;
    }
    if (part_size == 0) {
        off64_t end = lseek64(dev, 0, SEEK_END);

        if (end > 0)
            part_size = (uint64_t)end / SECTOR;
    }
    close(dev);
    /* --offset is only a default for a driver that reports no offset: when the driver knows
     * the partition, its value wins (verify proves it by reading the extents). */
    if (offset_given) {
        if (part_offset && part_offset != offset_given)
            out("EMMCMAP note: --offset %llu differs from the driver's %llu; the driver's value is used\n",
                (unsigned long long)offset_given, (unsigned long long)part_offset);
        else if (!part_offset)
            part_offset = offset_given;
    }
    if (part_size == 0 || part_offset == 0) {
        out("EMMCMAP refused: partition offset or size unknown (give --offset)\n");
        part_size = 0;
        return 6;
    }
    return 0;
}

static int map_file(struct file_map *map)
{
    struct stat64 st;
    uint32_t emode = 0;
    uint64_t logical = 0;
    int fd, rc;

    fd = open(map->path, RD_FLAGS);
    if (fd < 0) {
        out("EMMCMAP open %s failed errno=%d(%s)\n", map->path, errno, strerror(errno));
        return 2;
    }
    if (fstat64(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        out("EMMCMAP refused: %s is not a regular file\n", map->path);
        close(fd);
        return 6;
    }
    map->size = (uint64_t)st.st_size;
    map->name = base_name(map->path);
    if (map->size == 0 || map->size % SECTOR) {
        out("EMMCMAP refused: %s is %llu bytes, not a whole number of sectors\n", map->path,
            (unsigned long long)map->size);
        close(fd);
        return 6;
    }
    rc = check_node(fd);
    if (rc == 0)
        rc = geometry();
    if (rc) {
        close(fd);
        return rc;
    }
    if (devctl(fd, DCMD_FSYS_EMODE_GET, &emode, sizeof(emode), NULL) == EOK)
        map->inplace = (emode & QNX6FS_EMODE_INPLACE) != 0;
    map->count = 0;
    while (logical < map->size) {
        union fs_blkmap request;
        uint64_t physical, length;

        memset(&request, 0, sizeof(request));
        request.i.logical = (off64_t)logical;
        request.i.flags = FS_BMAP_DEVICE;
        rc = devctl(fd, DCMD_FSYS_MAP_OFFSET, &request, sizeof(request), NULL);
        if (rc != EOK) {
            out("EMMCMAP map-offset %s at %llu failed errno=%d(%s)\n", map->name,
                (unsigned long long)logical, rc, strerror(rc));
            close(fd);
            return 2;
        }
        physical = (uint64_t)request.o.physical;
        length = request.o.nbytes;
        if (length == 0 || physical % SECTOR || length % SECTOR) {
            out("EMMCMAP refused: %s at %llu maps to %llu+%llu, not whole sectors\n", map->name,
                (unsigned long long)logical, (unsigned long long)physical,
                (unsigned long long)length);
            close(fd);
            return 6;
        }
        if (length > map->size - logical)
            length = map->size - logical;
        if (physical + length > part_size * SECTOR) {
            out("EMMCMAP refused: %s at %llu maps past the end of %s\n", map->name,
                (unsigned long long)logical, node);
            close(fd);
            return 6;
        }
        if (map->count > 0) {
            struct extent *last = &map->ext[map->count - 1];

            if (last->dev_off + last->len == physical && last->file_off + last->len == logical) {
                last->len += length;
                logical += length;
                continue;
            }
        }
        if (map->count == MAX_EXTENTS) {
            out("EMMCMAP refused: %s has more than %d extents\n", map->name, MAX_EXTENTS);
            close(fd);
            return 6;
        }
        map->ext[map->count].file_off = logical;
        map->ext[map->count].dev_off = physical;
        map->ext[map->count].len = length;
        map->count++;
        logical += length;
    }
    close(fd);
    return 0;
}

static void print_map(int files)
{
    int f, e;

    map_crc = 0;
    out("MAP BEGIN\n");
    map_line("BB2DROID-EMMC-MAP 1\n");
    map_line("device %s offset %llu size %llu\n", node, (unsigned long long)part_offset,
             (unsigned long long)part_size);
    for (f = 0; f < files; f++)
        map_line("file %s bytes %llu inplace %d\n", maps[f].name, (unsigned long long)maps[f].size,
                 maps[f].inplace);
    for (f = 0; f < files; f++)
        for (e = 0; e < maps[f].count; e++)
            map_line("extent %s %llu %llu %llu\n", maps[f].name,
                     (unsigned long long)(maps[f].ext[e].file_off / SECTOR),
                     (unsigned long long)(part_offset + maps[f].ext[e].dev_off / SECTOR),
                     (unsigned long long)(maps[f].ext[e].len / SECTOR));
    out("crc32 %08x\n", (unsigned)map_crc);
    out("MAP END\n");
}

static int read_full(int fd, uint8_t *buf, size_t size, uint64_t at)
{
    size_t done = 0;

    while (done < size) {
        ssize_t got = pread64(fd, buf + done, size - done, (off64_t)(at + done));

        if (got <= 0)
            return -1;
        done += (size_t)got;
    }
    return 0;
}

static uint64_t count_differing(const uint8_t *a, const uint8_t *b, size_t size)
{
    uint64_t differing = 0;
    size_t i;

    for (i = 0; i < size; i++)
        differing += a[i] != b[i];
    return differing;
}

static int verify_file(const struct file_map *map, uint8_t *a, uint8_t *b, uint8_t *c)
{
    uint64_t compared = 0, differing = 0, differing_whole = 0;
    int fd, dev, whole, e, rc = 0;

    fd = open(map->path, RD_FLAGS);
    dev = open(node, RD_FLAGS);
    whole = open(WHOLE_NODE, RD_FLAGS);
    if (fd < 0 || dev < 0 || whole < 0) {
        out("EMMCMAP verify open failed errno=%d(%s)\n", errno, strerror(errno));
        if (fd >= 0)
            close(fd);
        if (dev >= 0)
            close(dev);
        if (whole >= 0)
            close(whole);
        return 2;
    }
    (void)fsync(fd); /* what the file system still holds in its cache goes to the eMMC first */
    for (e = 0; e < map->count && rc == 0; e++) {
        uint64_t done = 0;

        while (done < map->ext[e].len) {
            size_t size;

            /* --sample: the first and the last sample_bytes of the extent, nothing between */
            if (sample_bytes && done == sample_bytes && map->ext[e].len > 2 * sample_bytes)
                done = map->ext[e].len - sample_bytes;
            size = map->ext[e].len - done > CHUNK ? CHUNK : (size_t)(map->ext[e].len - done);
            if (sample_bytes && done < sample_bytes && size > sample_bytes - done)
                size = (size_t)(sample_bytes - done);

            if (read_full(fd, a, size, map->ext[e].file_off + done) ||
                read_full(dev, b, size, map->ext[e].dev_off + done) ||
                read_full(whole, c, size, part_offset * SECTOR + map->ext[e].dev_off + done)) {
                out("EMMCMAP verify read failed %s extent %d errno=%d(%s)\n", map->name, e, errno,
                    strerror(errno));
                rc = 2;
                break;
            }
            if (memcmp(a, b, size) != 0) {
                differing += count_differing(a, b, size);
                if (rc == 0)
                    out("EMMCMAP verify %s extent %d: %s differs from file byte %llu on\n",
                        map->name, e, node, (unsigned long long)(map->ext[e].file_off + done));
                rc = 3;
            }
            if (memcmp(a, c, size) != 0) {
                differing_whole += count_differing(a, c, size);
                if (rc == 0)
                    out("EMMCMAP verify %s extent %d: %s differs from file byte %llu on\n",
                        map->name, e, WHOLE_NODE, (unsigned long long)(map->ext[e].file_off + done));
                rc = 3;
            }
            compared += size;
            done += size;
        }
    }
    out("EMMCMAP verify %s extents=%d compared=%llu differing=%llu differing_whole=%llu\n",
        map->name, map->count, (unsigned long long)compared, (unsigned long long)differing,
        (unsigned long long)differing_whole);
    close(fd);
    close(dev);
    close(whole);
    return rc;
}

/* A failed "prepare" leaves no file behind: a later run starts from nothing. */
__attribute__((noinline)) static int prepare_failed(int fd, const char *path, int rc)
{
    close(fd);
    if (unlink(path) != 0)
        out("EMMCMAP unlink %s failed errno=%d(%s)\n", path, errno, strerror(errno));
    return rc;
}

/* The only open() with write access in the program: O_CREAT|O_EXCL (and O_LARGEFILE), so it can only create a new
 * file and never opens anything that exists, a device node included. build.sh checks that the
 * flags constant appears here and nowhere else. */
__attribute__((noinline)) static int cmd_prepare(const char *path, const char *bytes_text)
{
    char *end = NULL;
    unsigned long long bytes = strtoull(bytes_text, &end, 0);
    fs_emode_t emode;
    off64_t grow;
    struct stat64 st;
    int fd, rc;

    if (!end || *end || bytes == 0 || bytes % SECTOR) {
        out("EMMCMAP refused: size %s is not a positive multiple of %u\n", bytes_text, SECTOR);
        return 1;
    }
    fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_LARGEFILE, 0600);
    if (fd < 0) {
        out("EMMCMAP create %s failed errno=%d(%s)\n", path, errno, strerror(errno));
        return 2;
    }
    rc = check_node(fd);
    if (rc)
        return prepare_failed(fd, path, rc);
    memset(&emode, 0, sizeof(emode));
    emode.mask = QNX6FS_EMODE_INPLACE;
    emode.emode = QNX6FS_EMODE_INPLACE;
    rc = devctl(fd, DCMD_FSYS_EMODE_SET, &emode, sizeof(emode), NULL);
    if (rc != EOK) {
        out("EMMCMAP emode-set failed errno=%d(%s)\n", rc, strerror(rc));
        return prepare_failed(fd, path, 2);
    }
    grow = (off64_t)bytes;
    rc = devctl(fd, DCMD_FSYS_PREGROW_FILE, &grow, sizeof(grow), NULL);
    if (rc != EOK) {
        out("EMMCMAP pregrow failed errno=%d(%s)\n", rc, strerror(rc));
        return prepare_failed(fd, path, 2);
    }
    (void)fsync(fd);
    if (fstat64(fd, &st) != 0 || (unsigned long long)st.st_size != bytes) {
        out("EMMCMAP refused: %s is not %llu bytes after growing\n", path, bytes);
        return prepare_failed(fd, path, 3);
    }
    close(fd);
    out("EMMCMAP prepared %s bytes=%llu inplace=1\n", path, bytes);
    return 0;
}

static int cmd_space(const char *folder)
{
    struct statvfs64 sv;

    if (statvfs64(folder, &sv) != 0) {
        out("EMMCMAP statvfs %s failed errno=%d(%s)\n", folder, errno, strerror(errno));
        return 2;
    }
    out("EMMCMAP space %s free=%llu total=%llu\n", folder,
        (unsigned long long)sv.f_bavail * sv.f_frsize, (unsigned long long)sv.f_blocks * sv.f_frsize);
    return 0;
}

int main(int argc, char **argv)
{
    int index, files, f, rc = 0;
    const char *cmd;

    /* toolio opens the -l log for appending: it must be a regular file or not exist yet, never
     * a device node (stat follows a symbolic link to its target) */
    for (f = 1; f + 1 < argc; f++) {
        struct stat64 st;

        if (strcmp(argv[f], "-l") != 0)
            continue;
        if (strncmp(argv[f + 1], "/dev/", 5) == 0 ||
            (stat64(argv[f + 1], &st) == 0 && !S_ISREG(st.st_mode))) {
            out("EMMCMAP refused: the log %s is not a regular file\n", argv[f + 1]);
            return 6;
        }
    }
    index = tio_begin("EMMCMAP", argc, argv);

    while (index + 1 < argc && (strcmp(argv[index], "--offset") == 0 || strcmp(argv[index], "--sample") == 0)) {
        char *end = NULL;
        unsigned long long value = strtoull(argv[index + 1], &end, 0);

        if (strcmp(argv[index], "--offset") == 0) {
            offset_given = value;
            if (!end || *end || offset_given == 0)
                return tio_end(1, "usage: --offset <first sector of the partition, not 0>");
        } else {
            sample_bytes = value;
            if (!end || *end || sample_bytes == 0 || sample_bytes % SECTOR)
                return tio_end(1, "usage: --sample <bytes, a multiple of 512>");
        }
        index += 2;
    }
    if (index >= argc)
        return tio_end(1, "usage: emmc-map [-l log] [--offset n] prepare|map|verify|space ...");
    cmd = argv[index++];
    if (strcmp(cmd, "prepare") == 0) {
        if (argc - index != 2)
            return tio_end(1, "usage: emmc-map prepare <file> <bytes>");
        rc = cmd_prepare(argv[index], argv[index + 1]);
        return tio_end(rc, rc ? "not prepared" : "prepared");
    }
    if (strcmp(cmd, "space") == 0) {
        if (argc - index != 1)
            return tio_end(1, "usage: emmc-map space <folder>");
        rc = cmd_space(argv[index]);
        return tio_end(rc, rc ? "failed" : "ok");
    }
    if (strcmp(cmd, "map") != 0 && strcmp(cmd, "verify") != 0)
        return tio_end(1, "unknown command");
    files = argc - index;
    if (files < 1 || files > MAX_FILES)
        return tio_end(1, "between 1 and 8 files");
    for (f = 0; f < files && rc == 0; f++) {
        maps[f].path = argv[index + f];
        rc = map_file(&maps[f]);
    }
    if (rc)
        return tio_end(rc, "no map");
    if (strcmp(cmd, "verify") == 0) {
        uint8_t *a = malloc(CHUNK), *b = malloc(CHUNK), *c = malloc(CHUNK);

        if (!a || !b || !c)
            return tio_end(2, "out of memory");
        for (f = 0; f < files; f++) {
            int one = verify_file(&maps[f], a, b, c);

            if (one && (rc == 0 || one == 2))
                rc = one;
        }
        free(a);
        free(b);
        free(c);
        if (rc)
            return tio_end(rc, rc == 3 ? "map does not match the eMMC" : "verify failed");
    }
    print_map(files);
    return tio_end(0, strcmp(cmd, "verify") != 0 ? "map" : sample_bytes ? "map sampled" : "map verified");
}
